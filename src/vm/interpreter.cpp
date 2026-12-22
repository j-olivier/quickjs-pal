/*
 * QuickJS Javascript Engine
 *
 * function calls and bytecode interpreter
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

static JSValue js_call_c_function(JSContext *ctx, JSValueConst func_obj,
                                  JSValueConst this_obj,
                                  int argc, JSValueConst *argv, int flags)
{
    JSRuntime *rt = ctx->rt;
    JSCFunctionType func;
    JSObject *p;
    JSStackFrame sf_s, *sf = &sf_s, *prev_sf;
    JSValue ret_val;
    JSValueConst *arg_buf;
    uint8_t *stack_mark;
    int arg_count, i;
    JSCFunctionEnum cproto;

    p = JS_VALUE_GET_OBJ(func_obj);
    cproto = (JSCFunctionEnum)p->u.cfunc.cproto;
    arg_count = p->u.cfunc.length;

    /* better to always check stack overflow */
    if (rt->CheckStackOverflow(JS_CALL_STACK_OVERHEAD))
        return ctx->ThrowStackOverflow();

    prev_sf = rt->current_stack_frame;
    sf->prev_frame = prev_sf;
    rt->current_stack_frame = sf;
    ctx = p->u.cfunc.realm; /* change the current realm */
    sf->js_mode = 0;
    sf->cur_func = (JSValue)func_obj;
    sf->arg_count = argc;
    arg_buf = argv;
    stack_mark = rt->call_stack_top;

    if (unlikely(argc < arg_count)) {
        /* ensure that at least argc_count arguments are readable */
        arg_buf = (JSValueConst *)rt->CallStackAlloc(sizeof(arg_buf[0]) * arg_count);
        if (!arg_buf) {
            rt->current_stack_frame = prev_sf;
            return ctx->ThrowStackOverflow();
        }
        for(i = 0; i < argc; i++)
            arg_buf[i] = argv[i];
        for(i = argc; i < arg_count; i++)
            arg_buf[i] = JS_UNDEFINED;
        sf->arg_count = arg_count;
    }
    sf->arg_buf = (JSValue*)arg_buf;

    func = p->u.cfunc.c_function;
    switch(cproto) {
    case JS_CFUNC_constructor:
    case JS_CFUNC_constructor_or_func:
        if (!(flags & JS_CALL_FLAG_CONSTRUCTOR)) {
            if (cproto == JS_CFUNC_constructor) {
            not_a_constructor:
                ret_val = ctx->ThrowTypeError("must be called with new");
                break;
            } else {
                this_obj = JS_UNDEFINED;
            }
        }
        /* here this_obj is new_target */
        /* fall thru */
    case JS_CFUNC_generic:
        ret_val = func.generic(ctx, this_obj, argc, arg_buf);
        break;
    case JS_CFUNC_constructor_or_func_flags:
        ret_val = func.constructor_or_func_flags(ctx, func_obj, this_obj, argc, arg_buf, flags);
        break;
    case JS_CFUNC_constructor_magic:
    case JS_CFUNC_constructor_or_func_magic:
        if (!(flags & JS_CALL_FLAG_CONSTRUCTOR)) {
            if (cproto == JS_CFUNC_constructor_magic) {
                goto not_a_constructor;
            } else {
                this_obj = JS_UNDEFINED;
            }
        }
        /* fall thru */
    case JS_CFUNC_generic_magic:
        ret_val = func.generic_magic(ctx, this_obj, argc, arg_buf,
                                     p->u.cfunc.magic);
        break;
    case JS_CFUNC_getter:
        ret_val = func.getter(ctx, this_obj);
        break;
    case JS_CFUNC_setter:
        ret_val = func.setter(ctx, this_obj, arg_buf[0]);
        break;
    case JS_CFUNC_getter_magic:
        ret_val = func.getter_magic(ctx, this_obj, p->u.cfunc.magic);
        break;
    case JS_CFUNC_setter_magic:
        ret_val = func.setter_magic(ctx, this_obj, arg_buf[0], p->u.cfunc.magic);
        break;
    case JS_CFUNC_f_f:
        {
            double d1;

            if (unlikely(ctx->ToFloat64(&d1, arg_buf[0]))) {
                ret_val = JS_EXCEPTION;
                break;
            }
            ret_val = ctx->NewFloat64(func.f_f(d1));
        }
        break;
    case JS_CFUNC_f_f_f:
        {
            double d1, d2;

            if (unlikely(ctx->ToFloat64(&d1, arg_buf[0]))) {
                ret_val = JS_EXCEPTION;
                break;
            }
            if (unlikely(ctx->ToFloat64(&d2, arg_buf[1]))) {
                ret_val = JS_EXCEPTION;
                break;
            }
            ret_val = ctx->NewFloat64(func.f_f_f(d1, d2));
        }
        break;
    case JS_CFUNC_iterator_next:
        {
            int done;
            ret_val = func.iterator_next(ctx, this_obj, argc, arg_buf,
                                         &done, p->u.cfunc.magic);
            if (!JS_IsException(ret_val) && done != 2) {
                ret_val = js_create_iterator_result(ctx, ret_val, done);
            }
        }
        break;
    default:
        ret_val = ctx->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_call_c_function: unhandled cproto");
        break;
    }

    rt->call_stack_top = stack_mark;
    rt->current_stack_frame = sf->prev_frame;
    return ret_val;
}

static JSValue js_call_bound_function(JSContext *ctx, JSValueConst func_obj,
                                      JSValueConst this_obj,
                                      int argc, JSValueConst *argv, int flags)
{
    JSRuntime *rt = ctx->rt;
    JSObject *p;
    JSBoundFunction *bf;
    JSValueConst *arg_buf, new_target;
    uint8_t *stack_mark;
    JSValue ret_val;
    int arg_count, i;

    p = JS_VALUE_GET_OBJ(func_obj);
    bf = p->u.bound_function;
    arg_count = bf->argc + argc;
    if (rt->CheckStackOverflow(JS_CALL_STACK_OVERHEAD))
        return ctx->ThrowStackOverflow();
    stack_mark = rt->call_stack_top;
    arg_buf = (JSValueConst *)rt->CallStackAlloc(sizeof(JSValue) * arg_count);
    if (!arg_buf)
        return ctx->ThrowStackOverflow();
    for(i = 0; i < bf->argc; i++) {
        arg_buf[i] = bf->argv[i];
    }
    for(i = 0; i < argc; i++) {
        arg_buf[bf->argc + i] = argv[i];
    }
    if (flags & JS_CALL_FLAG_CONSTRUCTOR) {
        new_target = this_obj;
        if (js_same_value(ctx, func_obj, new_target))
            new_target = bf->func_obj;
        ret_val = ctx->CallConstructor2(bf->func_obj, new_target,
                                      arg_count, arg_buf);
    } else {
        ret_val = ctx->Call(bf->func_obj, bf->this_val,
                          arg_count, arg_buf);
    }
    rt->call_stack_top = stack_mark;
    return ret_val;
}

/* argument of OP_special_object */
enum class OPSpecialObjectEnum : uint8_t {
    OP_SPECIAL_OBJECT_ARGUMENTS,
    OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS,
    OP_SPECIAL_OBJECT_THIS_FUNC,
    OP_SPECIAL_OBJECT_NEW_TARGET,
    OP_SPECIAL_OBJECT_HOME_OBJECT,
    OP_SPECIAL_OBJECT_VAR_OBJECT,
    OP_SPECIAL_OBJECT_IMPORT_META,
};

#define FUNC_RET_AWAIT         0
#define FUNC_RET_YIELD         1
#define FUNC_RET_YIELD_STAR    2
#define FUNC_RET_INITIAL_YIELD 3

#ifdef OPCODE_ASM_LABEL
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-label"
#endif

/* argv[] is modified if (flags & JS_CALL_FLAG_COPY_ARGV) = 0. */
static JSValue JS_CallInternal(JSContext *caller_ctx, JSValueConst func_obj,
                               JSValueConst this_obj, JSValueConst new_target,
                               int argc, JSValue *argv, int flags)
{
    JSRuntime *rt = caller_ctx->rt;
    JSContext *ctx;
    JSObject *p;
    JSFunctionBytecode *b;
    JSStackFrame sf_s, *sf = &sf_s;
    const uint8_t *pc;
    int opcode, arg_allocated_size, i;
    JSValue *local_buf, *stack_buf, *var_buf, *arg_buf, *sp, ret_val, *pval;
    JSVarRef **var_refs;
    size_t frame_size;

#if !DIRECT_DISPATCH
#define SWITCH(pc)      switch (opcode = *pc++)
#define CASE(op)        case op
#define DEFAULT         default
#define BREAK           break
#else
#ifdef __cplusplus
    /* C++ has no GNU range-designated initializer ([a ... b] = v), so the
       table is filled positionally by a one-time init block instead; the
       end result is the same table as the C build below. */
    static const void *dispatch_table[256];
    static bool dispatch_table_init = ({
        int dispatch_table_idx = 0;
#define DEF(id, size, n_pop, n_push, f) dispatch_table[dispatch_table_idx++] = && case_OP_ ## id;
#if SHORT_OPCODES
#define def(id, size, n_pop, n_push, f)
#else
#define def(id, size, n_pop, n_push, f) dispatch_table[dispatch_table_idx++] = &&case_default;
#endif
#include "vm/quickjs-opcode.h"
        while (dispatch_table_idx < 256)
            dispatch_table[dispatch_table_idx++] = &&case_default;
        true;
    });
    (void)dispatch_table_init;
#else
    static const void * const dispatch_table[256] = {
#define DEF(id, size, n_pop, n_push, f) && case_OP_ ## id,
#if SHORT_OPCODES
#define def(id, size, n_pop, n_push, f)
#else
#define def(id, size, n_pop, n_push, f) && case_default,
#endif
#include "vm/quickjs-opcode.h"
        [ OP_COUNT ... 255 ] = &&case_default
    };
#endif
#define SWITCH(pc)      goto *dispatch_table[opcode = *pc++];
#ifdef OPCODE_ASM_LABEL
#define CASE(op)        case_ ## op: asm volatile("label_" #op ":\n.globl label_" #op); dummy_case_ ## op
#else
#define CASE(op)        case_ ## op
#endif
#define DEFAULT         case_default
#define BREAK           SWITCH(pc)
#endif

    if (js_poll_interrupts(caller_ctx))
        return JS_EXCEPTION;
    if (unlikely(func_obj.tag() != JS_TAG_OBJECT)) {
        if (flags & JS_CALL_FLAG_GENERATOR) {
            JSAsyncFunctionState *s = (JSAsyncFunctionState *)func_obj.as_ptr();
            /* func_obj get contains a pointer to JSFuncAsyncState */
            /* the stack frame is already allocated */
            sf = &s->frame;
            p = JS_VALUE_GET_OBJ(sf->cur_func);
            b = p->u.func.function_bytecode;
            ctx = b->realm;
            var_refs = p->u.func.var_refs;
            local_buf = arg_buf = sf->arg_buf;
            var_buf = sf->var_buf;
            stack_buf = sf->var_buf + b->var_count;
            sp = sf->cur_sp;
            sf->cur_sp = NULL; /* cur_sp is NULL if the function is running */
            pc = sf->cur_pc;
            sf->prev_frame = rt->current_stack_frame;
            rt->current_stack_frame = sf;
            if (s->throw_flag)
                goto exception;
            else
                goto restart;
        } else {
            goto not_a_function;
        }
    }
    p = JS_VALUE_GET_OBJ(func_obj);
    if (unlikely(p->class_id != JS_CLASS_BYTECODE_FUNCTION)) {
        JSClassCall *call_func;
        call_func = rt->class_array[p->class_id].call;
        if (!call_func) {
        not_a_function:
            return caller_ctx->ThrowTypeError("not a function");
        }
        return call_func(caller_ctx, func_obj, this_obj, argc,
                         (JSValueConst *)argv, flags);
    }
    b = p->u.func.function_bytecode;

    if (unlikely(rt->reg_vm) && b->func_kind == JS_FUNC_NORMAL &&
        js_reg_ready(caller_ctx, b))
        return js_reg_call(caller_ctx, func_obj, p, b, this_obj, new_target,
                           argc, argv, 0);

    if (unlikely(argc < b->arg_count || (flags & JS_CALL_FLAG_COPY_ARGV))) {
        arg_allocated_size = b->arg_count;
    } else {
        arg_allocated_size = 0;
    }

    frame_size = sizeof(JSValue) * (arg_allocated_size + b->var_count +
                                    b->stack_size) +
        sizeof(JSVarRef *) * b->var_ref_count;
    if (rt->CheckStackOverflow(JS_CALL_STACK_OVERHEAD))
        return caller_ctx->ThrowStackOverflow();

    local_buf = (JSValue *)rt->CallStackAlloc(frame_size);
    if (!local_buf)
        return caller_ctx->ThrowStackOverflow();

    sf->js_mode = b->js_mode;
    arg_buf = argv;
    sf->arg_count = argc;
    sf->cur_func = (JSValue)func_obj;
    var_refs = p->u.func.var_refs;

    if (unlikely(arg_allocated_size)) {
        int n = min_int(argc, b->arg_count);
        arg_buf = local_buf;
        for(i = 0; i < n; i++)
            arg_buf[i] = caller_ctx->DupValue(argv[i]);
        for(; i < b->arg_count; i++)
            arg_buf[i] = JS_UNDEFINED;
        sf->arg_count = b->arg_count;
    }
    var_buf = local_buf + arg_allocated_size;
    sf->var_buf = var_buf;
    sf->arg_buf = arg_buf;

    for(i = 0; i < b->var_count; i++)
        var_buf[i] = JS_UNDEFINED;

    stack_buf = var_buf + b->var_count;
    sf->var_refs = (JSVarRef **)(stack_buf + b->stack_size);
    for(i = 0; i < b->var_ref_count; i++)
        sf->var_refs[i] = NULL;
    sp = stack_buf;
    pc = b->byte_code_buf;
    sf->prev_frame = rt->current_stack_frame;
    rt->current_stack_frame = sf;
    ctx = b->realm; /* set the current realm */

 restart:
    for(;;) {
        int call_argc;
        JSValue *call_argv;

        SWITCH(pc) {
        CASE(OP_push_i32):
            *sp++ = ctx->NewInt32(get_u32(pc));
            pc += 4;
            BREAK;
        CASE(OP_push_bigint_i32):
            *sp++ = __JS_NewShortBigInt(ctx, (int)get_u32(pc));
            pc += 4;
            BREAK;
        CASE(OP_push_const):
            *sp++ = ctx->DupValue(b->cpool[get_u32(pc)]);
            pc += 4;
            BREAK;
#if SHORT_OPCODES
        CASE(OP_push_minus1):
        CASE(OP_push_0):
        CASE(OP_push_1):
        CASE(OP_push_2):
        CASE(OP_push_3):
        CASE(OP_push_4):
            *sp++ = ctx->NewInt32(opcode - OP_push_0);
            BREAK;
        CASE(OP_push_i8):
            *sp++ = ctx->NewInt32(get_i8(pc));
            pc += 1;
            BREAK;
        CASE(OP_push_i16):
            *sp++ = ctx->NewInt32(get_i16(pc));
            pc += 2;
            BREAK;
        CASE(OP_push_const8):
            *sp++ = ctx->DupValue(b->cpool[*pc++]);
            BREAK;
        CASE(OP_fclosure8):
            *sp++ = js_closure(ctx, ctx->DupValue(b->cpool[*pc++]), var_refs, sf, FALSE);
            if (unlikely(JS_IsException(sp[-1])))
                goto exception;
            BREAK;
        CASE(OP_push_empty_string):
            *sp++ = ctx->AtomToString(JS_ATOM_empty_string);
            BREAK;
#endif
        CASE(OP_push_atom_value):
            *sp++ = ctx->AtomToValue(get_u32(pc));
            pc += 4;
            BREAK;
        CASE(OP_undefined):
            *sp++ = JS_UNDEFINED;
            BREAK;
        CASE(OP_null):
            *sp++ = JS_NULL;
            BREAK;
        CASE(OP_push_this):
            /* OP_push_this is only called at the start of a function */
            {
                JSValue val;
                if (!(b->js_mode & JS_MODE_STRICT)) {
                    uint32_t tag = this_obj.tag();
                    if (likely(tag == JS_TAG_OBJECT))
                        goto normal_this;
                    if (tag == JS_TAG_NULL || tag == JS_TAG_UNDEFINED) {
                        val = ctx->DupValue(ctx->global_obj);
                    } else {
                        val = ctx->ToObject(this_obj);
                        if (JS_IsException(val))
                            goto exception;
                    }
                } else {
                normal_this:
                    val = ctx->DupValue(this_obj);
                }
                *sp++ = val;
            }
            BREAK;
        CASE(OP_push_false):
            *sp++ = JS_FALSE;
            BREAK;
        CASE(OP_push_true):
            *sp++ = JS_TRUE;
            BREAK;
        CASE(OP_object):
            *sp++ = ctx->NewObject();
            if (unlikely(JS_IsException(sp[-1])))
                goto exception;
            BREAK;
        CASE(OP_special_object):
            {
                OPSpecialObjectEnum arg = (OPSpecialObjectEnum)*pc++;
                switch(arg) {
                case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_ARGUMENTS:
                    *sp++ = js_build_arguments(ctx, argc, (JSValueConst *)argv);
                    if (unlikely(JS_IsException(sp[-1])))
                        goto exception;
                    break;
                case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS:
                    *sp++ = js_build_mapped_arguments(ctx, argc, (JSValueConst *)argv,
                                                      sf, min_int(argc, b->arg_count));
                    if (unlikely(JS_IsException(sp[-1])))
                        goto exception;
                    break;
                case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_THIS_FUNC:
                    *sp++ = ctx->DupValue(sf->cur_func);
                    break;
                case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_NEW_TARGET:
                    *sp++ = ctx->DupValue(new_target);
                    break;
                case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_HOME_OBJECT:
                    {
                        JSObject *p1;
                        p1 = p->u.func.home_object;
                        if (unlikely(!p1))
                            *sp++ = JS_UNDEFINED;
                        else
                            *sp++ = ctx->DupValue(JS_MKPTR(JS_TAG_OBJECT, p1));
                    }
                    break;
                case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_VAR_OBJECT:
                    *sp++ = ctx->NewObjectProto(JS_NULL);
                    if (unlikely(JS_IsException(sp[-1])))
                        goto exception;
                    break;
                case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_IMPORT_META:
                    *sp++ = js_import_meta(ctx);
                    if (unlikely(JS_IsException(sp[-1])))
                        goto exception;
                    break;
                default:
                    ctx->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "OP_special_object: unhandled arg");
                    goto exception;
                }
            }
            BREAK;
        CASE(OP_rest):
            {
                int first = get_u16(pc);
                pc += 2;
                first = min_int(first, argc);
                *sp++ = js_create_array(ctx, argc - first, (JSValueConst *)(argv + first));
                if (unlikely(JS_IsException(sp[-1])))
                    goto exception;
            }
            BREAK;

        CASE(OP_drop):
            ctx->FreeValue(sp[-1]);
            sp--;
            BREAK;
        CASE(OP_nip):
            ctx->FreeValue(sp[-2]);
            sp[-2] = sp[-1];
            sp--;
            BREAK;
        CASE(OP_nip1): /* a b c -> b c */
            ctx->FreeValue(sp[-3]);
            sp[-3] = sp[-2];
            sp[-2] = sp[-1];
            sp--;
            BREAK;
        CASE(OP_dup):
            sp[0] = ctx->DupValue(sp[-1]);
            sp++;
            BREAK;
        CASE(OP_dup2): /* a b -> a b a b */
            sp[0] = ctx->DupValue(sp[-2]);
            sp[1] = ctx->DupValue(sp[-1]);
            sp += 2;
            BREAK;
        CASE(OP_dup3): /* a b c -> a b c a b c */
            sp[0] = ctx->DupValue(sp[-3]);
            sp[1] = ctx->DupValue(sp[-2]);
            sp[2] = ctx->DupValue(sp[-1]);
            sp += 3;
            BREAK;
        CASE(OP_dup1): /* a b -> a a b */
            sp[0] = sp[-1];
            sp[-1] = ctx->DupValue(sp[-2]);
            sp++;
            BREAK;
        CASE(OP_insert2): /* obj a -> a obj a (dup_x1) */
            sp[0] = sp[-1];
            sp[-1] = sp[-2];
            sp[-2] = ctx->DupValue(sp[0]);
            sp++;
            BREAK;
        CASE(OP_insert3): /* obj prop a -> a obj prop a (dup_x2) */
            sp[0] = sp[-1];
            sp[-1] = sp[-2];
            sp[-2] = sp[-3];
            sp[-3] = ctx->DupValue(sp[0]);
            sp++;
            BREAK;
        CASE(OP_insert4): /* this obj prop a -> a this obj prop a */
            sp[0] = sp[-1];
            sp[-1] = sp[-2];
            sp[-2] = sp[-3];
            sp[-3] = sp[-4];
            sp[-4] = ctx->DupValue(sp[0]);
            sp++;
            BREAK;
        CASE(OP_perm3): /* obj a b -> a obj b (213) */
            {
                JSValue tmp;
                tmp = sp[-2];
                sp[-2] = sp[-3];
                sp[-3] = tmp;
            }
            BREAK;
        CASE(OP_rot3l): /* x a b -> a b x (231) */
            {
                JSValue tmp;
                tmp = sp[-3];
                sp[-3] = sp[-2];
                sp[-2] = sp[-1];
                sp[-1] = tmp;
            }
            BREAK;
        CASE(OP_rot4l): /* x a b c -> a b c x */
            {
                JSValue tmp;
                tmp = sp[-4];
                sp[-4] = sp[-3];
                sp[-3] = sp[-2];
                sp[-2] = sp[-1];
                sp[-1] = tmp;
            }
            BREAK;
        CASE(OP_rot5l): /* x a b c d -> a b c d x */
            {
                JSValue tmp;
                tmp = sp[-5];
                sp[-5] = sp[-4];
                sp[-4] = sp[-3];
                sp[-3] = sp[-2];
                sp[-2] = sp[-1];
                sp[-1] = tmp;
            }
            BREAK;
        CASE(OP_rot3r): /* a b x -> x a b (312) */
            {
                JSValue tmp;
                tmp = sp[-1];
                sp[-1] = sp[-2];
                sp[-2] = sp[-3];
                sp[-3] = tmp;
            }
            BREAK;
        CASE(OP_perm4): /* obj prop a b -> a obj prop b */
            {
                JSValue tmp;
                tmp = sp[-2];
                sp[-2] = sp[-3];
                sp[-3] = sp[-4];
                sp[-4] = tmp;
            }
            BREAK;
        CASE(OP_perm5): /* this obj prop a b -> a this obj prop b */
            {
                JSValue tmp;
                tmp = sp[-2];
                sp[-2] = sp[-3];
                sp[-3] = sp[-4];
                sp[-4] = sp[-5];
                sp[-5] = tmp;
            }
            BREAK;
        CASE(OP_swap): /* a b -> b a */
            {
                JSValue tmp;
                tmp = sp[-2];
                sp[-2] = sp[-1];
                sp[-1] = tmp;
            }
            BREAK;
        CASE(OP_swap2): /* a b c d -> c d a b */
            {
                JSValue tmp1, tmp2;
                tmp1 = sp[-4];
                tmp2 = sp[-3];
                sp[-4] = sp[-2];
                sp[-3] = sp[-1];
                sp[-2] = tmp1;
                sp[-1] = tmp2;
            }
            BREAK;

        CASE(OP_fclosure):
            {
                JSValue bfunc = ctx->DupValue(b->cpool[get_u32(pc)]);
                pc += 4;
                *sp++ = js_closure(ctx, bfunc, var_refs, sf, FALSE);
                if (unlikely(JS_IsException(sp[-1])))
                    goto exception;
            }
            BREAK;
#if SHORT_OPCODES
        CASE(OP_call0):
        CASE(OP_call1):
        CASE(OP_call2):
        CASE(OP_call3):
            call_argc = opcode - OP_call0;
            goto has_call_argc;
#endif
        CASE(OP_call):
        CASE(OP_tail_call):
            {
                call_argc = get_u16(pc);
                pc += 2;
                goto has_call_argc;
            has_call_argc:
                call_argv = sp - call_argc;
                sf->cur_pc = pc;
                ret_val = JS_CallInternal(ctx, call_argv[-1], JS_UNDEFINED,
                                          JS_UNDEFINED, call_argc, call_argv, 0);
                if (unlikely(JS_IsException(ret_val)))
                    goto exception;
                if (opcode == OP_tail_call)
                    goto done;
                for(i = -1; i < call_argc; i++)
                    ctx->FreeValue(call_argv[i]);
                sp -= call_argc + 1;
                *sp++ = ret_val;
            }
            BREAK;
        CASE(OP_call_constructor):
            {
                call_argc = get_u16(pc);
                pc += 2;
                call_argv = sp - call_argc;
                sf->cur_pc = pc;
                ret_val = JS_CallConstructorInternal(ctx, call_argv[-2],
                                                     call_argv[-1],
                                                     call_argc, call_argv, 0);
                if (unlikely(JS_IsException(ret_val)))
                    goto exception;
                for(i = -2; i < call_argc; i++)
                    ctx->FreeValue(call_argv[i]);
                sp -= call_argc + 2;
                *sp++ = ret_val;
            }
            BREAK;
        CASE(OP_call_method):
        CASE(OP_tail_call_method):
            {
                call_argc = get_u16(pc);
                pc += 2;
                call_argv = sp - call_argc;
                sf->cur_pc = pc;
                ret_val = JS_CallInternal(ctx, call_argv[-1], call_argv[-2],
                                          JS_UNDEFINED, call_argc, call_argv, 0);
                if (unlikely(JS_IsException(ret_val)))
                    goto exception;
                if (opcode == OP_tail_call_method)
                    goto done;
                for(i = -2; i < call_argc; i++)
                    ctx->FreeValue(call_argv[i]);
                sp -= call_argc + 2;
                *sp++ = ret_val;
            }
            BREAK;
        CASE(OP_array_from):
            call_argc = get_u16(pc);
            pc += 2;
            ret_val = js_create_array_free(ctx, call_argc, sp - call_argc);
            sp -= call_argc;
            if (unlikely(JS_IsException(ret_val)))
                goto exception;
            *sp++ = ret_val;
            BREAK;

        CASE(OP_apply):
            {
                int magic;
                magic = get_u16(pc);
                pc += 2;
                sf->cur_pc = pc;

                ret_val = js_function_apply(ctx, sp[-3], 2, (JSValueConst *)&sp[-2], magic);
                if (unlikely(JS_IsException(ret_val)))
                    goto exception;
                ctx->FreeValue(sp[-3]);
                ctx->FreeValue(sp[-2]);
                ctx->FreeValue(sp[-1]);
                sp -= 3;
                *sp++ = ret_val;
            }
            BREAK;
        CASE(OP_return):
            ret_val = *--sp;
            goto done;
        CASE(OP_return_undef):
            ret_val = JS_UNDEFINED;
            goto done;

        CASE(OP_check_ctor_return):
            /* return TRUE if 'this' should be returned */
            if (!JS_IsObject(sp[-1])) {
                if (!JS_IsUndefined(sp[-1])) {
                    caller_ctx->ThrowTypeError("derived class constructor must return an object or undefined");
                    goto exception;
                }
                sp[0] = JS_TRUE;
            } else {
                sp[0] = JS_FALSE;
            }
            sp++;
            BREAK;
        CASE(OP_check_ctor):
            if (JS_IsUndefined(new_target)) {
            non_ctor_call:
                ctx->ThrowTypeError("class constructors must be invoked with 'new'");
                goto exception;
            }
            BREAK;
        CASE(OP_init_ctor):
            {
                JSValue super, ret;
                sf->cur_pc = pc;
                if (JS_IsUndefined(new_target))
                    goto non_ctor_call;
                super = ctx->GetPrototype(func_obj);
                if (JS_IsException(super))
                    goto exception;
                ret = ctx->CallConstructor2(super, new_target, argc, (JSValueConst *)argv);
                ctx->FreeValue(super);
                if (JS_IsException(ret))
                    goto exception;
                *sp++ = ret;
            }
            BREAK;
        CASE(OP_check_brand):
            {
                int ret = JS_CheckBrand(ctx, sp[-2], sp[-1]);
                if (ret < 0)
                    goto exception;
                if (!ret) {
                    ctx->ThrowTypeError("invalid brand on object");
                    goto exception;
                }
            }
            BREAK;
        CASE(OP_add_brand):
            if (JS_AddBrand(ctx, sp[-2], sp[-1]) < 0)
                goto exception;
            ctx->FreeValue(sp[-2]);
            ctx->FreeValue(sp[-1]);
            sp -= 2;
            BREAK;

        CASE(OP_throw):
            ctx->Throw(*--sp);
            goto exception;

        CASE(OP_throw_error):
#define JS_THROW_VAR_RO             0
#define JS_THROW_VAR_REDECL         1
#define JS_THROW_VAR_UNINITIALIZED  2
#define JS_THROW_ERROR_DELETE_SUPER   3
#define JS_THROW_ERROR_ITERATOR_THROW 4
#define JS_THROW_ERROR_INVALID_LVALUE_CALL 5
            {
                JSAtom atom;
                int type;
                atom = get_u32(pc);
                type = pc[4];
                pc += 5;
                if (type == JS_THROW_VAR_RO)
                    ctx->ThrowTypeErrorReadOnly(JS_PROP_THROW, atom);
                else
                if (type == JS_THROW_VAR_REDECL)
                    ctx->ThrowSyntaxErrorVarRedeclaration(atom);
                else
                if (type == JS_THROW_VAR_UNINITIALIZED)
                    ctx->ThrowReferenceErrorUninitialized(atom);
                else
                if (type == JS_THROW_ERROR_DELETE_SUPER)
                    ctx->ThrowReferenceError("unsupported reference to 'super'");
                else
                if (type == JS_THROW_ERROR_ITERATOR_THROW)
                    ctx->ThrowTypeError("iterator does not have a throw method");
                else
                if (type == JS_THROW_ERROR_INVALID_LVALUE_CALL)
                    ctx->ThrowReferenceError("invalid assignment left-hand side");
                else
                    ctx->ThrowInternalError("invalid throw var type %d", type);
            }
            goto exception;

        CASE(OP_eval):
            {
                JSValueConst obj;
                int scope_idx;
                call_argc = get_u16(pc);
                scope_idx = get_u16(pc + 2) + ARG_SCOPE_END;
                pc += 4;
                call_argv = sp - call_argc;
                sf->cur_pc = pc;
                if (js_same_value(ctx, call_argv[-1], ctx->eval_obj)) {
                    if (call_argc >= 1)
                        obj = call_argv[0];
                    else
                        obj = JS_UNDEFINED;
                    ret_val = JS_EvalObject(ctx, JS_UNDEFINED, obj,
                                            JS_EVAL_TYPE_DIRECT, scope_idx);
                } else {
                    ret_val = JS_CallInternal(ctx, call_argv[-1], JS_UNDEFINED,
                                              JS_UNDEFINED, call_argc, call_argv, 0);
                }
                if (unlikely(JS_IsException(ret_val)))
                    goto exception;
                for(i = -1; i < call_argc; i++)
                    ctx->FreeValue(call_argv[i]);
                sp -= call_argc + 1;
                *sp++ = ret_val;
            }
            BREAK;
            /* could merge with OP_apply */
        CASE(OP_apply_eval):
            {
                int scope_idx;
                uint32_t len;
                JSValue *tab;
                JSValueConst obj;

                scope_idx = get_u16(pc) + ARG_SCOPE_END;
                pc += 2;
                sf->cur_pc = pc;
                tab = build_arg_list(ctx, &len, sp[-1]);
                if (!tab)
                    goto exception;
                if (js_same_value(ctx, sp[-2], ctx->eval_obj)) {
                    if (len >= 1)
                        obj = tab[0];
                    else
                        obj = JS_UNDEFINED;
                    ret_val = JS_EvalObject(ctx, JS_UNDEFINED, obj,
                                            JS_EVAL_TYPE_DIRECT, scope_idx);
                } else {
                    ret_val = ctx->Call(sp[-2], JS_UNDEFINED, len,
                                      (JSValueConst *)tab);
                }
                free_arg_list(ctx, tab, len);
                if (unlikely(JS_IsException(ret_val)))
                    goto exception;
                ctx->FreeValue(sp[-2]);
                ctx->FreeValue(sp[-1]);
                sp -= 2;
                *sp++ = ret_val;
            }
            BREAK;

        CASE(OP_regexp):
            {
                sp[-2] = JS_NewRegexp(ctx, sp[-2], sp[-1]);
                sp--;
                if (JS_IsException(sp[-1]))
                    goto exception;
            }
            BREAK;

        CASE(OP_get_super):
            {
                JSValue proto;
                sf->cur_pc = pc;
                proto = ctx->GetPrototype(sp[-1]);
                if (JS_IsException(proto))
                    goto exception;
                ctx->FreeValue(sp[-1]);
                sp[-1] = proto;
            }
            BREAK;

        CASE(OP_import):
            {
                JSValue val;
                sf->cur_pc = pc;
                val = js_dynamic_import(ctx, sp[-2], sp[-1]);
                if (JS_IsException(val))
                    goto exception;
                ctx->FreeValue(sp[-2]);
                ctx->FreeValue(sp[-1]);
                sp--;
                sp[-1] = val;
            }
            BREAK;

        CASE(OP_get_var_undef):
        CASE(OP_get_var):
            {
                int idx;
                JSValue val;
                idx = get_u16(pc);
                pc += 2;
                val = *var_refs[idx]->pvalue;
                if (unlikely(JS_IsUninitialized(val))) {
                    JSClosureVar *cv = &b->closure_var[idx];
                    if (cv->is_lexical) {
                        ctx->ThrowReferenceErrorUninitialized(cv->var_name);
                        goto exception;
                    } else {
                        sf->cur_pc = pc;
                        sp[0] = ctx->GetPropertyInternal(ctx->global_obj,
                                                       cv->var_name,
                                                       ctx->global_obj,
                                                       opcode - OP_get_var_undef);
                        if (JS_IsException(sp[0]))
                            goto exception;
                    }
                } else {
                    sp[0] = ctx->DupValue(val);
                }
                sp++;
            }
            BREAK;

        CASE(OP_put_var):
        CASE(OP_put_var_init):
            {
                int idx, ret;
                JSVarRef *var_ref;
                idx = get_u16(pc);
                pc += 2;
                var_ref = var_refs[idx];
                if (unlikely(JS_IsUninitialized(*var_ref->pvalue) ||
                             var_ref->is_const)) {
                    JSClosureVar *cv = &b->closure_var[idx];
                    if (var_ref->is_lexical) {
                        if (opcode == OP_put_var_init)
                            goto put_var_ok;
                        if (JS_IsUninitialized(*var_ref->pvalue))
                            ctx->ThrowReferenceErrorUninitialized(cv->var_name);
                        else
                            ctx->ThrowTypeErrorReadOnly(JS_PROP_THROW, cv->var_name);
                        goto exception;
                    } else {
                        sf->cur_pc = pc;
                        ret = ctx->HasProperty(ctx->global_obj, cv->var_name);
                        if (ret < 0)
                            goto exception;
                        if (ret == 0 && is_strict_mode(ctx)) {
                            ctx->ThrowReferenceErrorNotDefined(cv->var_name);
                            goto exception;
                        }
                        ret = ctx->SetPropertyInternal(ctx->global_obj, cv->var_name, sp[-1],
                                                     ctx->global_obj, JS_PROP_THROW_STRICT);
                        sp--;
                        if (ret < 0)
                            goto exception;
                    }
                } else {
                put_var_ok:
                   set_value(ctx, var_ref->pvalue, sp[-1]);
                   sp--;
                }
            }
            BREAK;
        CASE(OP_get_loc):
            {
                int idx;
                idx = get_u16(pc);
                pc += 2;
                sp[0] = ctx->DupValue(var_buf[idx]);
                sp++;
            }
            BREAK;
        CASE(OP_put_loc):
            {
                int idx;
                idx = get_u16(pc);
                pc += 2;
                set_value(ctx, &var_buf[idx], sp[-1]);
                sp--;
            }
            BREAK;
        CASE(OP_set_loc):
            {
                int idx;
                idx = get_u16(pc);
                pc += 2;
                set_value(ctx, &var_buf[idx], ctx->DupValue(sp[-1]));
            }
            BREAK;
        CASE(OP_get_arg):
            {
                int idx;
                idx = get_u16(pc);
                pc += 2;
                sp[0] = ctx->DupValue(arg_buf[idx]);
                sp++;
            }
            BREAK;
        CASE(OP_put_arg):
            {
                int idx;
                idx = get_u16(pc);
                pc += 2;
                set_value(ctx, &arg_buf[idx], sp[-1]);
                sp--;
            }
            BREAK;
        CASE(OP_set_arg):
            {
                int idx;
                idx = get_u16(pc);
                pc += 2;
                set_value(ctx, &arg_buf[idx], ctx->DupValue(sp[-1]));
            }
            BREAK;

#if SHORT_OPCODES
        CASE(OP_get_loc8): *sp++ = ctx->DupValue(var_buf[*pc++]); BREAK;
        CASE(OP_put_loc8): set_value(ctx, &var_buf[*pc++], *--sp); BREAK;
        CASE(OP_set_loc8): set_value(ctx, &var_buf[*pc++], ctx->DupValue(sp[-1])); BREAK;

        CASE(OP_get_loc0): *sp++ = ctx->DupValue(var_buf[0]); BREAK;
        CASE(OP_get_loc1): *sp++ = ctx->DupValue(var_buf[1]); BREAK;
        CASE(OP_get_loc2): *sp++ = ctx->DupValue(var_buf[2]); BREAK;
        CASE(OP_get_loc3): *sp++ = ctx->DupValue(var_buf[3]); BREAK;
        CASE(OP_put_loc0): set_value(ctx, &var_buf[0], *--sp); BREAK;
        CASE(OP_put_loc1): set_value(ctx, &var_buf[1], *--sp); BREAK;
        CASE(OP_put_loc2): set_value(ctx, &var_buf[2], *--sp); BREAK;
        CASE(OP_put_loc3): set_value(ctx, &var_buf[3], *--sp); BREAK;
        CASE(OP_set_loc0): set_value(ctx, &var_buf[0], ctx->DupValue(sp[-1])); BREAK;
        CASE(OP_set_loc1): set_value(ctx, &var_buf[1], ctx->DupValue(sp[-1])); BREAK;
        CASE(OP_set_loc2): set_value(ctx, &var_buf[2], ctx->DupValue(sp[-1])); BREAK;
        CASE(OP_set_loc3): set_value(ctx, &var_buf[3], ctx->DupValue(sp[-1])); BREAK;
        CASE(OP_get_arg0): *sp++ = ctx->DupValue(arg_buf[0]); BREAK;
        CASE(OP_get_arg1): *sp++ = ctx->DupValue(arg_buf[1]); BREAK;
        CASE(OP_get_arg2): *sp++ = ctx->DupValue(arg_buf[2]); BREAK;
        CASE(OP_get_arg3): *sp++ = ctx->DupValue(arg_buf[3]); BREAK;
        CASE(OP_put_arg0): set_value(ctx, &arg_buf[0], *--sp); BREAK;
        CASE(OP_put_arg1): set_value(ctx, &arg_buf[1], *--sp); BREAK;
        CASE(OP_put_arg2): set_value(ctx, &arg_buf[2], *--sp); BREAK;
        CASE(OP_put_arg3): set_value(ctx, &arg_buf[3], *--sp); BREAK;
        CASE(OP_set_arg0): set_value(ctx, &arg_buf[0], ctx->DupValue(sp[-1])); BREAK;
        CASE(OP_set_arg1): set_value(ctx, &arg_buf[1], ctx->DupValue(sp[-1])); BREAK;
        CASE(OP_set_arg2): set_value(ctx, &arg_buf[2], ctx->DupValue(sp[-1])); BREAK;
        CASE(OP_set_arg3): set_value(ctx, &arg_buf[3], ctx->DupValue(sp[-1])); BREAK;
        CASE(OP_get_var_ref0): *sp++ = ctx->DupValue(*var_refs[0]->pvalue); BREAK;
        CASE(OP_get_var_ref1): *sp++ = ctx->DupValue(*var_refs[1]->pvalue); BREAK;
        CASE(OP_get_var_ref2): *sp++ = ctx->DupValue(*var_refs[2]->pvalue); BREAK;
        CASE(OP_get_var_ref3): *sp++ = ctx->DupValue(*var_refs[3]->pvalue); BREAK;
        CASE(OP_put_var_ref0): set_value(ctx, var_refs[0]->pvalue, *--sp); BREAK;
        CASE(OP_put_var_ref1): set_value(ctx, var_refs[1]->pvalue, *--sp); BREAK;
        CASE(OP_put_var_ref2): set_value(ctx, var_refs[2]->pvalue, *--sp); BREAK;
        CASE(OP_put_var_ref3): set_value(ctx, var_refs[3]->pvalue, *--sp); BREAK;
        CASE(OP_set_var_ref0): set_value(ctx, var_refs[0]->pvalue, ctx->DupValue(sp[-1])); BREAK;
        CASE(OP_set_var_ref1): set_value(ctx, var_refs[1]->pvalue, ctx->DupValue(sp[-1])); BREAK;
        CASE(OP_set_var_ref2): set_value(ctx, var_refs[2]->pvalue, ctx->DupValue(sp[-1])); BREAK;
        CASE(OP_set_var_ref3): set_value(ctx, var_refs[3]->pvalue, ctx->DupValue(sp[-1])); BREAK;
#endif

        CASE(OP_get_var_ref):
            {
                int idx;
                JSValue val;
                idx = get_u16(pc);
                pc += 2;
                val = *var_refs[idx]->pvalue;
                sp[0] = ctx->DupValue(val);
                sp++;
            }
            BREAK;
        CASE(OP_put_var_ref):
            {
                int idx;
                idx = get_u16(pc);
                pc += 2;
                set_value(ctx, var_refs[idx]->pvalue, sp[-1]);
                sp--;
            }
            BREAK;
        CASE(OP_set_var_ref):
            {
                int idx;
                idx = get_u16(pc);
                pc += 2;
                set_value(ctx, var_refs[idx]->pvalue, ctx->DupValue(sp[-1]));
            }
            BREAK;
        CASE(OP_get_var_ref_check):
            {
                int idx;
                JSValue val;
                idx = get_u16(pc);
                pc += 2;
                val = *var_refs[idx]->pvalue;
                if (unlikely(JS_IsUninitialized(val))) {
                    ctx->ThrowReferenceErrorUninitialized2(b, idx, TRUE);
                    goto exception;
                }
                sp[0] = ctx->DupValue(val);
                sp++;
            }
            BREAK;
        CASE(OP_put_var_ref_check):
            {
                int idx;
                idx = get_u16(pc);
                pc += 2;
                if (unlikely(JS_IsUninitialized(*var_refs[idx]->pvalue))) {
                    ctx->ThrowReferenceErrorUninitialized2(b, idx, TRUE);
                    goto exception;
                }
                set_value(ctx, var_refs[idx]->pvalue, sp[-1]);
                sp--;
            }
            BREAK;
        CASE(OP_put_var_ref_check_init):
            {
                int idx;
                idx = get_u16(pc);
                pc += 2;
                if (unlikely(!JS_IsUninitialized(*var_refs[idx]->pvalue))) {
                    ctx->ThrowReferenceErrorUninitialized2(b, idx, TRUE);
                    goto exception;
                }
                set_value(ctx, var_refs[idx]->pvalue, sp[-1]);
                sp--;
            }
            BREAK;
        CASE(OP_set_loc_uninitialized):
            {
                int idx;
                idx = get_u16(pc);
                pc += 2;
                set_value(ctx, &var_buf[idx], JS_UNINITIALIZED);
            }
            BREAK;
        CASE(OP_get_loc_check):
            {
                int idx;
                idx = get_u16(pc);
                pc += 2;
                if (unlikely(JS_IsUninitialized(var_buf[idx]))) {
                    ctx->ThrowReferenceErrorUninitialized2(b, idx, FALSE);
                    goto exception;
                }
                sp[0] = ctx->DupValue(var_buf[idx]);
                sp++;
            }
            BREAK;
        CASE(OP_get_loc_checkthis):
            {
                int idx;
                idx = get_u16(pc);
                pc += 2;
                if (unlikely(JS_IsUninitialized(var_buf[idx]))) {
                    caller_ctx->ThrowReferenceErrorUninitialized2(b, idx, FALSE);
                    goto exception;
                }
                sp[0] = ctx->DupValue(var_buf[idx]);
                sp++;
            }
            BREAK;
        CASE(OP_put_loc_check):
            {
                int idx;
                idx = get_u16(pc);
                pc += 2;
                if (unlikely(JS_IsUninitialized(var_buf[idx]))) {
                    ctx->ThrowReferenceErrorUninitialized2(b, idx, FALSE);
                    goto exception;
                }
                set_value(ctx, &var_buf[idx], sp[-1]);
                sp--;
            }
            BREAK;
        CASE(OP_set_loc_check):
            {
                int idx;
                idx = get_u16(pc);
                pc += 2;
                if (unlikely(JS_IsUninitialized(var_buf[idx]))) {
                    ctx->ThrowReferenceErrorUninitialized2(b, idx, FALSE);
                    goto exception;
                }
                set_value(ctx, &var_buf[idx], ctx->DupValue(sp[-1]));
            }
            BREAK;
        CASE(OP_put_loc_check_init):
            {
                int idx;
                idx = get_u16(pc);
                pc += 2;
                if (unlikely(!JS_IsUninitialized(var_buf[idx]))) {
                    ctx->ThrowReferenceError("'this' can be initialized only once");
                    goto exception;
                }
                set_value(ctx, &var_buf[idx], sp[-1]);
                sp--;
            }
            BREAK;
        CASE(OP_close_loc):
            {
                int idx;
                idx = get_u16(pc);
                pc += 2;
                close_lexical_var(ctx, b, sf, idx);
            }
            BREAK;

        CASE(OP_make_loc_ref):
        CASE(OP_make_arg_ref):
        CASE(OP_make_var_ref_ref):
            {
                JSVarRef *var_ref;
                JSProperty *pr;
                JSAtom atom;
                int idx;
                atom = get_u32(pc);
                idx = get_u16(pc + 4);
                pc += 6;
                *sp++ = ctx->NewObjectProto(JS_NULL);
                if (unlikely(JS_IsException(sp[-1])))
                    goto exception;
                if (opcode == OP_make_var_ref_ref) {
                    var_ref = var_refs[idx];
                    js_rc(var_ref)->ref_count++;
                } else {
                    var_ref = get_var_ref(ctx, sf, idx, opcode == OP_make_arg_ref);
                    if (!var_ref)
                        goto exception;
                }
                pr = add_property(ctx, JS_VALUE_GET_OBJ(sp[-1]), atom,
                                  JS_PROP_WRITABLE | JS_PROP_VARREF);
                if (!pr) {
                    free_var_ref(rt, var_ref);
                    goto exception;
                }
                pr->u.var_ref = var_ref;
                *sp++ = ctx->AtomToValue(atom);
            }
            BREAK;
        CASE(OP_make_var_ref):
            {
                JSAtom atom;
                atom = get_u32(pc);
                pc += 4;
                sf->cur_pc = pc;

                if (JS_GetGlobalVarRef(ctx, atom, sp))
                    goto exception;
                sp += 2;
            }
            BREAK;

        CASE(OP_goto):
            pc += (int32_t)get_u32(pc);
            if (unlikely(js_poll_interrupts(ctx)))
                goto exception;
            BREAK;
#if SHORT_OPCODES
        CASE(OP_goto16):
            pc += (int16_t)get_u16(pc);
            if (unlikely(js_poll_interrupts(ctx)))
                goto exception;
            BREAK;
        CASE(OP_goto8):
            pc += (int8_t)pc[0];
            if (unlikely(js_poll_interrupts(ctx)))
                goto exception;
            BREAK;
#endif
        CASE(OP_if_true):
            {
                int res;
                JSValue op1;

                op1 = sp[-1];
                pc += 4;
                if ((uint32_t)op1.tag() <= JS_TAG_UNDEFINED) {
                    res = op1.as_int();
                } else {
                    res = JS_ToBoolFree(ctx, op1);
                }
                sp--;
                if (res) {
                    pc += (int32_t)get_u32(pc - 4) - 4;
                }
                if (unlikely(js_poll_interrupts(ctx)))
                    goto exception;
            }
            BREAK;
        CASE(OP_if_false):
            {
                int res;
                JSValue op1;

                op1 = sp[-1];
                pc += 4;
                /* quick and dirty test for JS_TAG_INT, JS_TAG_BOOL, JS_TAG_NULL and JS_TAG_UNDEFINED */
                if ((uint32_t)op1.tag() <= JS_TAG_UNDEFINED) {
                    res = op1.as_int();
                } else {
                    res = JS_ToBoolFree(ctx, op1);
                }
                sp--;
                if (!res) {
                    pc += (int32_t)get_u32(pc - 4) - 4;
                }
                if (unlikely(js_poll_interrupts(ctx)))
                    goto exception;
            }
            BREAK;
#if SHORT_OPCODES
        CASE(OP_if_true8):
            {
                int res;
                JSValue op1;

                op1 = sp[-1];
                pc += 1;
                if ((uint32_t)op1.tag() <= JS_TAG_UNDEFINED) {
                    res = op1.as_int();
                } else {
                    res = JS_ToBoolFree(ctx, op1);
                }
                sp--;
                if (res) {
                    pc += (int8_t)pc[-1] - 1;
                }
                if (unlikely(js_poll_interrupts(ctx)))
                    goto exception;
            }
            BREAK;
        CASE(OP_if_false8):
            {
                int res;
                JSValue op1;

                op1 = sp[-1];
                pc += 1;
                if ((uint32_t)op1.tag() <= JS_TAG_UNDEFINED) {
                    res = op1.as_int();
                } else {
                    res = JS_ToBoolFree(ctx, op1);
                }
                sp--;
                if (!res) {
                    pc += (int8_t)pc[-1] - 1;
                }
                if (unlikely(js_poll_interrupts(ctx)))
                    goto exception;
            }
            BREAK;
#endif
        CASE(OP_catch):
            {
                int32_t diff;
                diff = get_u32(pc);
                int off = b->pc_offset(pc + diff);
                if (unlikely(off < 0)) {
                    ctx->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "catch target outside of the bytecode");
                    goto exception;
                }
                sp[0] = ctx->NewCatchOffset(off);
                sp++;
                pc += 4;
            }
            BREAK;
        CASE(OP_gosub):
            {
                int32_t diff;
                diff = get_u32(pc);
                /* XXX: should have a different tag to avoid security flaw */
                int off = b->pc_offset(pc + 4);
                if (unlikely(off < 0)) {
                    ctx->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "gosub return outside of the bytecode");
                    goto exception;
                }
                sp[0] = ctx->NewInt32(off);
                sp++;
                pc += diff;
            }
            BREAK;
        CASE(OP_ret):
            {
                JSValue op1;
                uint32_t pos;
                const uint8_t *pc1;
                op1 = sp[-1];
                if (unlikely(op1.tag() != JS_TAG_INT))
                    goto ret_fail;
                pos = op1.as_int();
                if (unlikely(!b->pc_at((int)pos, &pc1))) {
                ret_fail:
                    ctx->ThrowInternalError("invalid ret value");
                    goto exception;
                }
                sp--;
                pc = pc1;
            }
            BREAK;

        CASE(OP_for_in_start):
            sf->cur_pc = pc;
            if (js_for_in_start(ctx, sp))
                goto exception;
            BREAK;
        CASE(OP_for_in_next):
            sf->cur_pc = pc;
            if (js_for_in_next(ctx, sp))
                goto exception;
            sp += 2;
            BREAK;
        CASE(OP_for_of_start):
            sf->cur_pc = pc;
            if (js_for_of_start(ctx, sp, FALSE))
                goto exception;
            sp += 1;
            *sp++ = ctx->NewCatchOffset(0);
            BREAK;
        CASE(OP_for_of_next):
            {
                int offset = -3 - pc[0];
                pc += 1;
                sf->cur_pc = pc;
                if (js_for_of_next(ctx, sp, offset))
                    goto exception;
                sp += 2;
            }
            BREAK;
        CASE(OP_for_await_of_next):
            sf->cur_pc = pc;
            if (js_for_await_of_next(ctx, sp))
                goto exception;
            sp++;
            BREAK;
        CASE(OP_for_await_of_start):
            sf->cur_pc = pc;
            if (js_for_of_start(ctx, sp, TRUE))
                goto exception;
            sp += 1;
            *sp++ = ctx->NewCatchOffset(0);
            BREAK;
        CASE(OP_iterator_get_value_done):
            sf->cur_pc = pc;
            if (js_iterator_get_value_done(ctx, sp))
                goto exception;
            sp += 1;
            BREAK;
        CASE(OP_iterator_check_object):
            if (unlikely(!JS_IsObject(sp[-1]))) {
                ctx->ThrowTypeError("iterator must return an object");
                goto exception;
            }
            BREAK;

        CASE(OP_iterator_close):
            /* iter_obj next catch_offset -> */
            sp--; /* drop the catch offset to avoid getting caught by exception */
            ctx->FreeValue(sp[-1]); /* drop the next method */
            sp--;
            if (!JS_IsUndefined(sp[-1])) {
                sf->cur_pc = pc;
                if (ctx->IteratorClose(sp[-1], FALSE))
                    goto exception;
                ctx->FreeValue(sp[-1]);
            }
            sp--;
            BREAK;
        CASE(OP_nip_catch):
            {
                JSValue ret_val;
                /* catch_offset ... ret_val -> ret_eval */
                ret_val = *--sp;
                while (sp > stack_buf &&
                       (sp[-1]).tag() != JS_TAG_CATCH_OFFSET) {
                    ctx->FreeValue(*--sp);
                }
                if (unlikely(sp == stack_buf)) {
                    ctx->ThrowInternalError("nip_catch");
                    ctx->FreeValue(ret_val);
                    goto exception;
                }
                sp[-1] = ret_val;
            }
            BREAK;

        CASE(OP_using_dispose_init):
            sp[0] = JS_UNINITIALIZED;
            sp++;
            BREAK;

        CASE(OP_using_dispose):
            {
                int idx;
                JSValueConst val, method;
                JSValue ret, error_state;

                idx = get_u16(pc);
                pc += 2;
                val = var_buf[idx];
                method = var_buf[idx + 1];
                error_state = sp[-1];

                if (JS_IsNull(val) || JS_IsUndefined(val) ||
                    JS_IsUninitialized(val)) {
                    /* null/undefined (spec-permitted) or uninitialized
                       (declaration threw before assignment). */
                } else {
                    sf->cur_pc = pc;
                    ret = ctx->Call(method, val, 0, NULL);
                    if (JS_IsException(ret)) {
                        JSValue new_error = ctx->GetException();
                        if (!JS_IsUninitialized(error_state)) {
                            JSValue se;
                            se = js_new_suppressed_error(ctx, new_error,
                                                         error_state);
                            ctx->FreeValue(new_error);
                            ctx->FreeValue(error_state);
                            if (JS_IsException(se)) {
                                sp[-1] = ctx->GetException();
                            } else {
                                sp[-1] = se;
                            }
                        } else {
                            sp[-1] = new_error;
                        }
                    } else {
                        ctx->FreeValue(ret);
                    }
                }
            }
            BREAK;

        CASE(OP_using_dispose_async):
            {
                int idx;
                JSValueConst val, method;
                JSValue ret;

                idx = get_u16(pc);
                pc += 2;
                val = var_buf[idx];
                method = var_buf[idx + 1];

                if (JS_IsNull(val) || JS_IsUndefined(val) ||
                    JS_IsUninitialized(val)) {
                    sp[0] = JS_UNDEFINED;
                    sp++;
                } else {
                    sf->cur_pc = pc;
                    ret = ctx->Call(method, val, 0, NULL);
                    if (JS_IsException(ret))
                        goto exception;
                    sp[0] = ret;
                    sp++;
                }
            }
            BREAK;

        CASE(OP_using_dispose_merge):
            {
                JSValue new_error = sp[-1];
                JSValue error_state = sp[-2];
                sp--;
                if (!JS_IsUninitialized(error_state)) {
                    JSValue se = js_new_suppressed_error(ctx, new_error,
                                                         error_state);
                    ctx->FreeValue(new_error);
                    ctx->FreeValue(error_state);
                    if (JS_IsException(se)) {
                        sp[-1] = ctx->GetException();
                    } else {
                        sp[-1] = se;
                    }
                } else {
                    sp[-1] = new_error;
                }
            }
            BREAK;

        CASE(OP_using_dispose_end):
            {
                JSValue error_state = sp[-1];
                sp--;
                if (!JS_IsUninitialized(error_state)) {
                    ctx->Throw(error_state);
                    goto exception;
                }
            }
            BREAK;

        CASE(OP_using_check):
            {
                int hint = pc[0];
                JSValue method;
                pc += 1;
                sf->cur_pc = pc;
                if (js_op_using_check(ctx, sp[-1], hint, &method))
                    goto exception;
                sp[0] = method;
                sp++;
            }
            BREAK;

        CASE(OP_iterator_next):
            /* stack: iter_obj next catch_offset val */
            {
                JSValue ret;
                sf->cur_pc = pc;
                ret = ctx->Call(sp[-3], sp[-4],
                              1, (JSValueConst *)(sp - 1));
                if (JS_IsException(ret))
                    goto exception;
                ctx->FreeValue(sp[-1]);
                sp[-1] = ret;
            }
            BREAK;

        CASE(OP_iterator_call):
            /* stack: iter_obj next catch_offset val */
            {
                JSValue method, ret;
                BOOL ret_flag;
                int flags;
                flags = *pc++;
                sf->cur_pc = pc;
                method = ctx->GetProperty(sp[-4], (flags & 1) ?
                                        JS_ATOM_throw : JS_ATOM_return);
                if (JS_IsException(method))
                    goto exception;
                if (JS_IsUndefined(method) || JS_IsNull(method)) {
                    ret_flag = TRUE;
                } else {
                    if (flags & 2) {
                        /* no argument */
                        ret = JS_CallFree(ctx, method, sp[-4],
                                          0, NULL);
                    } else {
                        ret = JS_CallFree(ctx, method, sp[-4],
                                          1, (JSValueConst *)(sp - 1));
                    }
                    if (JS_IsException(ret))
                        goto exception;
                    ctx->FreeValue(sp[-1]);
                    sp[-1] = ret;
                    ret_flag = FALSE;
                }
                sp[0] = ctx->NewBool(ret_flag);
                sp += 1;
            }
            BREAK;

        CASE(OP_lnot):
            {
                int res;
                JSValue op1;

                op1 = sp[-1];
                if ((uint32_t)op1.tag() <= JS_TAG_UNDEFINED) {
                    res = op1.as_int() != 0;
                } else {
                    res = JS_ToBoolFree(ctx, op1);
                }
                sp[-1] = ctx->NewBool(!res);
            }
            BREAK;

#define GET_FIELD_INLINE(name, keep, is_length)                         \
            {                                                           \
                JSValue val, obj;                                       \
                JSAtom atom;                                            \
                JSObject *p;                                            \
                JSProperty *pr;                                         \
                JSShapeProperty *prs;                                   \
                                                                        \
                if (is_length) {                                        \
                    atom = JS_ATOM_length;                              \
                } else {                                                \
                    atom = get_u32(pc);                                 \
                    pc += 4;                                            \
                }                                                       \
                                                                        \
                obj = sp[-1];                                           \
                if (likely(obj.tag() == JS_TAG_OBJECT)) {   \
                    p = JS_VALUE_GET_OBJ(obj);                          \
                    for(;;) {                                           \
                        prs = find_own_property(&pr, p, atom);          \
                        if (prs) {                                      \
                            /* found */                                 \
                            if (unlikely(prs->flags & JS_PROP_TMASK))   \
                                    goto name ## _slow_path;            \
                            val = ctx->DupValue(pr->u.value);        \
                            break;                                      \
                        }                                               \
                        if (unlikely(p->is_exotic)) {                   \
                            /* XXX: should avoid the slow path for arrays \
                               and typed arrays by ensuring that 'prop' is \
                               not numeric */                           \
                            obj = JS_MKPTR(JS_TAG_OBJECT, p);           \
                            goto name ## _slow_path;                    \
                        }                                               \
                        p = p->shape->proto;                            \
                        if (!p) {                                       \
                            val = JS_UNDEFINED;                         \
                            break;                                      \
                        }                                               \
                    }                                                   \
                } else {                                                \
                name ## _slow_path:                                     \
                    sf->cur_pc = pc;                                    \
                    val = ctx->GetPropertyInternal(obj, atom, sp[-1], 0); \
                    if (unlikely(JS_IsException(val)))                  \
                        goto exception;                                 \
                }                                                       \
                if (keep) {                                             \
                    *sp++ = val;                                        \
                } else {                                                \
                    ctx->FreeValue(sp[-1]);                          \
                    sp[-1] = val;                                       \
                }                                                       \
            }

            
        CASE(OP_get_field):
            GET_FIELD_INLINE(get_field, 0, 0);
            BREAK;

        CASE(OP_get_field2):
            GET_FIELD_INLINE(get_field2, 1, 0);
            BREAK;

#if SHORT_OPCODES
        CASE(OP_get_length):
            GET_FIELD_INLINE(get_length, 0, 1);
            BREAK;
#endif
            
        CASE(OP_put_field):
            {
                int ret;
                JSValue obj;
                JSAtom atom;
                JSObject *p;
                JSProperty *pr;
                JSShapeProperty *prs;

                atom = get_u32(pc);
                pc += 4;

                obj = sp[-2];
                if (likely(obj.tag() == JS_TAG_OBJECT)) {
                    p = JS_VALUE_GET_OBJ(obj);
                    prs = find_own_property(&pr, p, atom);
                    if (!prs)
                        goto put_field_slow_path;
                    if (likely((prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE |
                                              JS_PROP_LENGTH)) == JS_PROP_WRITABLE)) {
                        /* fast path */
                        set_value(ctx, &pr->u.value, sp[-1]);
                    } else {
                        goto put_field_slow_path;
                    }
                    ctx->FreeValue(obj);
                    sp -= 2;
                } else {
                put_field_slow_path:
                    sf->cur_pc = pc;
                    ret = ctx->SetPropertyInternal(obj, atom, sp[-1], obj,
                                                 JS_PROP_THROW_STRICT);
                    ctx->FreeValue(obj);
                    sp -= 2;
                    if (unlikely(ret < 0))
                        goto exception;
                }
                
            }
            BREAK;

        CASE(OP_private_symbol):
            {
                JSAtom atom;
                JSValue val;

                atom = get_u32(pc);
                pc += 4;
                val = JS_NewSymbolFromAtom(ctx, atom, JS_ATOM_TYPE_PRIVATE);
                if (JS_IsException(val))
                    goto exception;
                *sp++ = val;
            }
            BREAK;

        CASE(OP_get_private_field):
            {
                JSValue val;

                val = JS_GetPrivateField(ctx, sp[-2], sp[-1]);
                ctx->FreeValue(sp[-1]);
                ctx->FreeValue(sp[-2]);
                sp[-2] = val;
                sp--;
                if (unlikely(JS_IsException(val)))
                    goto exception;
            }
            BREAK;

        CASE(OP_put_private_field):
            {
                int ret;
                ret = JS_SetPrivateField(ctx, sp[-3], sp[-1], sp[-2]);
                ctx->FreeValue(sp[-3]);
                ctx->FreeValue(sp[-1]);
                sp -= 3;
                if (unlikely(ret < 0))
                    goto exception;
            }
            BREAK;

        CASE(OP_define_private_field):
            {
                int ret;
                ret = JS_DefinePrivateField(ctx, sp[-3], sp[-2], sp[-1]);
                ctx->FreeValue(sp[-2]);
                sp -= 2;
                if (unlikely(ret < 0))
                    goto exception;
            }
            BREAK;

        CASE(OP_define_field):
            {
                int ret;
                JSAtom atom;
                atom = get_u32(pc);
                pc += 4;

                ret = ctx->DefinePropertyValue(sp[-2], atom, sp[-1],
                                             JS_PROP_C_W_E | JS_PROP_THROW);
                sp--;
                if (unlikely(ret < 0))
                    goto exception;
            }
            BREAK;

        CASE(OP_set_name):
            {
                int ret;
                JSAtom atom;
                atom = get_u32(pc);
                pc += 4;

                ret = JS_DefineObjectName(ctx, sp[-1], atom, JS_PROP_CONFIGURABLE);
                if (unlikely(ret < 0))
                    goto exception;
            }
            BREAK;
        CASE(OP_set_name_computed):
            {
                int ret;
                ret = JS_DefineObjectNameComputed(ctx, sp[-1], sp[-2], JS_PROP_CONFIGURABLE);
                if (unlikely(ret < 0))
                    goto exception;
            }
            BREAK;
        CASE(OP_set_proto):
            {
                JSValue proto;
                sf->cur_pc = pc;
                proto = sp[-1];
                if (JS_IsObject(proto) || JS_IsNull(proto)) {
                    if (JS_SetPrototypeInternal(ctx, sp[-2], proto, TRUE) < 0)
                        goto exception;
                }
                ctx->FreeValue(proto);
                sp--;
            }
            BREAK;
        CASE(OP_set_home_object):
            js_method_set_home_object(ctx, sp[-1], sp[-2]);
            BREAK;
        CASE(OP_define_method):
        CASE(OP_define_method_computed):
            {
                JSValue getter, setter, value;
                JSValueConst obj;
                JSAtom atom;
                int flags, ret, op_flags;
                BOOL is_computed;
#define OP_DEFINE_METHOD_METHOD 0
#define OP_DEFINE_METHOD_GETTER 1
#define OP_DEFINE_METHOD_SETTER 2
#define OP_DEFINE_METHOD_ENUMERABLE 4

                is_computed = (opcode == OP_define_method_computed);
                if (is_computed) {
                    atom = ctx->ValueToAtom(sp[-2]);
                    if (unlikely(atom == JS_ATOM_NULL))
                        goto exception;
                    opcode += OP_define_method - OP_define_method_computed;
                } else {
                    atom = get_u32(pc);
                    pc += 4;
                }
                op_flags = *pc++;

                obj = sp[-2 - is_computed];
                flags = JS_PROP_HAS_CONFIGURABLE | JS_PROP_CONFIGURABLE |
                    JS_PROP_HAS_ENUMERABLE | JS_PROP_THROW;
                if (op_flags & OP_DEFINE_METHOD_ENUMERABLE)
                    flags |= JS_PROP_ENUMERABLE;
                op_flags &= 3;
                value = JS_UNDEFINED;
                getter = JS_UNDEFINED;
                setter = JS_UNDEFINED;
                if (op_flags == OP_DEFINE_METHOD_METHOD) {
                    value = sp[-1];
                    flags |= JS_PROP_HAS_VALUE | JS_PROP_HAS_WRITABLE | JS_PROP_WRITABLE;
                } else if (op_flags == OP_DEFINE_METHOD_GETTER) {
                    getter = sp[-1];
                    flags |= JS_PROP_HAS_GET;
                } else {
                    setter = sp[-1];
                    flags |= JS_PROP_HAS_SET;
                }
                ret = js_method_set_properties(ctx, sp[-1], atom, flags, obj);
                if (ret >= 0) {
                    ret = ctx->DefineProperty(obj, atom, value,
                                            getter, setter, flags);
                }
                ctx->FreeValue(sp[-1]);
                if (is_computed) {
                    ctx->FreeAtom(atom);
                    ctx->FreeValue(sp[-2]);
                }
                sp -= 1 + is_computed;
                if (unlikely(ret < 0))
                    goto exception;
            }
            BREAK;

        CASE(OP_define_class):
        CASE(OP_define_class_computed):
            {
                int class_flags;
                JSAtom atom;

                atom = get_u32(pc);
                class_flags = pc[4];
                pc += 5;
                if (js_op_define_class(ctx, sp, atom, class_flags,
                                       var_refs, sf,
                                       (opcode == OP_define_class_computed)) < 0)
                    goto exception;
            }
            BREAK;

#define GET_ARRAY_EL_INLINE(name, keep)                                 \
            {                                                           \
                JSValue val, obj, prop;                                 \
                JSObject *p;                                            \
                uint32_t idx;                                           \
                                                                        \
                obj = sp[-2];                                           \
                prop = sp[-1];                                          \
                if (likely(obj.tag() == JS_TAG_OBJECT &&    \
                           prop.tag() == JS_TAG_INT)) {     \
                    p = JS_VALUE_GET_OBJ(obj);                          \
                    idx = prop.as_int();                       \
                    if (unlikely(p->class_id != JS_CLASS_ARRAY))        \
                        goto name ## _slow_path;                        \
                    if (unlikely(idx >= p->u.array.count))              \
                        goto name ## _slow_path;                        \
                    val = ctx->DupValue(p->u.array.u.values[idx]);   \
                } else {                                                \
                    name ## _slow_path:                                 \
                    sf->cur_pc = pc;                                    \
                    val = JS_GetPropertyValue(ctx, obj, prop);          \
                    if (unlikely(JS_IsException(val))) {                \
                        if (keep)                                       \
                            sp[-1] = JS_UNDEFINED;                      \
                        else                                            \
                            sp--;                                       \
                        goto exception;                                 \
                    }                                                   \
                }                                                       \
                if (keep) {                                             \
                    sp[-1] = val;                                       \
                } else {                                                \
                    ctx->FreeValue(obj);                             \
                    sp[-2] = val;                                       \
                    sp--;                                               \
                }                                                       \
            }
            
        CASE(OP_get_array_el):
            GET_ARRAY_EL_INLINE(get_array_el, 0);
            BREAK;

        CASE(OP_get_array_el2):
            GET_ARRAY_EL_INLINE(get_array_el2, 1);
            BREAK;

        CASE(OP_get_array_el3):
            {
                JSValue val;
                JSObject *p;
                uint32_t idx;

                if (likely((sp[-2]).tag() == JS_TAG_OBJECT &&
                           (sp[-1]).tag() == JS_TAG_INT)) {
                    p = JS_VALUE_GET_OBJ(sp[-2]);
                    idx = (sp[-1]).as_int();
                    if (unlikely(p->class_id != JS_CLASS_ARRAY))
                        goto get_array_el3_slow_path;
                    if (unlikely(idx >= p->u.array.count))
                        goto get_array_el3_slow_path;
                    val = ctx->DupValue(p->u.array.u.values[idx]);
                } else {
                get_array_el3_slow_path:
                    switch ((sp[-1]).tag()) {
                    case JS_TAG_INT:
                    case JS_TAG_STRING:
                    case JS_TAG_SYMBOL:
                        /* undefined and null are tested in JS_GetPropertyValue() */
                        break;
                    default:
                        /* must be tested before JS_ToPropertyKey */
                        if (unlikely(JS_IsUndefined(sp[-2]) || JS_IsNull(sp[-2]))) {
                            ctx->ThrowTypeError("value has no property");
                            goto exception;
                        }
                        sf->cur_pc = pc;
                        ret_val = ctx->ToPropertyKey(sp[-1]);
                        if (JS_IsException(ret_val))
                            goto exception;
                        ctx->FreeValue(sp[-1]);
                        sp[-1] = ret_val;
                        break;
                    }
                    sf->cur_pc = pc;
                    val = JS_GetPropertyValue(ctx, sp[-2], ctx->DupValue(sp[-1]));
                    if (unlikely(JS_IsException(val)))
                        goto exception;
                }
                *sp++ = val;
            }
            BREAK;
            
        CASE(OP_get_ref_value):
            {
                JSValue val;
                JSAtom atom;
                int ret;
                
                sf->cur_pc = pc;
                atom = ctx->ValueToAtom(sp[-1]);
                if (atom == JS_ATOM_NULL)
                    goto exception;
                if (unlikely(JS_IsUndefined(sp[-2]))) {
                    ctx->ThrowReferenceErrorNotDefined(atom);
                    ctx->FreeAtom(atom);
                    goto exception;
                }
                ret = ctx->HasProperty(sp[-2], atom);
                if (unlikely(ret <= 0)) {
                    if (ret < 0) {
                        ctx->FreeAtom(atom);
                        goto exception;
                    }
                    if (is_strict_mode(ctx)) {
                        ctx->ThrowReferenceErrorNotDefined(atom);
                        ctx->FreeAtom(atom);
                        goto exception;
                    } 
                    val = JS_UNDEFINED;
                } else {
                    val = ctx->GetProperty(sp[-2], atom);
                }
                ctx->FreeAtom(atom);
                if (unlikely(JS_IsException(val)))
                    goto exception;
                sp[0] = val;
                sp++;
            }
            BREAK;

        CASE(OP_get_super_value):
            {
                JSValue val;
                JSAtom atom;
                sf->cur_pc = pc;
                atom = ctx->ValueToAtom(sp[-1]);
                if (unlikely(atom == JS_ATOM_NULL))
                    goto exception;
                val = ctx->GetPropertyInternal(sp[-2], atom, sp[-3], FALSE);
                ctx->FreeAtom(atom);
                if (unlikely(JS_IsException(val)))
                    goto exception;
                ctx->FreeValue(sp[-1]);
                ctx->FreeValue(sp[-2]);
                ctx->FreeValue(sp[-3]);
                sp[-3] = val;
                sp -= 2;
            }
            BREAK;

        CASE(OP_put_array_el):
            {
                int ret;
                JSObject *p;
                uint32_t idx;

                if (likely((sp[-3]).tag() == JS_TAG_OBJECT &&
                           (sp[-2]).tag() == JS_TAG_INT)) {
                    p = JS_VALUE_GET_OBJ(sp[-3]);
                    idx = (sp[-2]).as_int();
                    if (unlikely(p->class_id != JS_CLASS_ARRAY))
                        goto put_array_el_slow_path;
                    if (unlikely(idx >= (uint32_t)p->u.array.count)) {
                        uint32_t new_len, array_len;
                        if (unlikely(idx != (uint32_t)p->u.array.count ||
                                     !p->fast_array ||
                                     !can_extend_fast_array(p))) {
                            goto put_array_el_slow_path;
                        }
                        if (likely(p->prop[0].u.value.tag() != JS_TAG_INT))
                            goto put_array_el_slow_path;
                        /* cannot overflow otherwise the length would not be an integer */
                        new_len = idx + 1;
                        if (unlikely(new_len > p->u.array.u1.size))
                            goto put_array_el_slow_path;
                        array_len = p->prop[0].u.value.as_int();
                        if (new_len > array_len) {
                            if (unlikely(!(get_shape_prop(p->shape)->flags & JS_PROP_WRITABLE)))
                                goto put_array_el_slow_path;
                            p->prop[0].u.value = ctx->NewInt32(new_len);
                        }
                        p->u.array.count = new_len;
                        p->u.array.u.values[idx] = sp[-1];
                    } else {
                        set_value(ctx, &p->u.array.u.values[idx], sp[-1]);
                    }
                    ctx->FreeValue(sp[-3]);
                    sp -= 3;
                } else {
                put_array_el_slow_path:
                    sf->cur_pc = pc;
                    ret = JS_SetPropertyValue(ctx, sp[-3], sp[-2], sp[-1], JS_PROP_THROW_STRICT);
                    ctx->FreeValue(sp[-3]);
                    sp -= 3;
                    if (unlikely(ret < 0))
                        goto exception;
                }
            }
            BREAK;

        CASE(OP_put_ref_value):
            {
                int ret;
                JSAtom atom;
                sf->cur_pc = pc;
                atom = ctx->ValueToAtom(sp[-2]);
                if (unlikely(atom == JS_ATOM_NULL))
                    goto exception;
                if (unlikely(JS_IsUndefined(sp[-3]))) {
                    if (is_strict_mode(ctx)) {
                        ctx->ThrowReferenceErrorNotDefined(atom);
                        ctx->FreeAtom(atom);
                        goto exception;
                    } else {
                        sp[-3] = ctx->DupValue(ctx->global_obj);
                    }
                }
                ret = ctx->HasProperty(sp[-3], atom);
                if (unlikely(ret <= 0)) {
                    if (unlikely(ret < 0)) {
                        ctx->FreeAtom(atom);
                        goto exception;
                    }
                    if (is_strict_mode(ctx)) {
                        ctx->ThrowReferenceErrorNotDefined(atom);
                        ctx->FreeAtom(atom);
                        goto exception;
                    }
                }
                ret = ctx->SetPropertyInternal(sp[-3], atom, sp[-1], sp[-3], JS_PROP_THROW_STRICT);
                ctx->FreeAtom(atom);
                ctx->FreeValue(sp[-2]);
                ctx->FreeValue(sp[-3]);
                sp -= 3;
                if (unlikely(ret < 0))
                    goto exception;
            }
            BREAK;

        CASE(OP_put_super_value):
            {
                int ret;
                JSAtom atom;
                sf->cur_pc = pc;
                if ((sp[-3]).tag() != JS_TAG_OBJECT) {
                    ctx->ThrowTypeErrorNotAnObject();
                    goto exception;
                }
                atom = ctx->ValueToAtom(sp[-2]);
                if (unlikely(atom == JS_ATOM_NULL))
                    goto exception;
                ret = ctx->SetPropertyInternal(sp[-3], atom, sp[-1], sp[-4],
                                             JS_PROP_THROW_STRICT);
                ctx->FreeAtom(atom);
                ctx->FreeValue(sp[-4]);
                ctx->FreeValue(sp[-3]);
                ctx->FreeValue(sp[-2]);
                sp -= 4;
                if (ret < 0)
                    goto exception;
            }
            BREAK;

        CASE(OP_define_array_el):
            {
                int ret;
                ret = JS_DefinePropertyValueValue(ctx, sp[-3], ctx->DupValue(sp[-2]), sp[-1],
                                                  JS_PROP_C_W_E | JS_PROP_THROW);
                sp -= 1;
                if (unlikely(ret < 0))
                    goto exception;
            }
            BREAK;

        CASE(OP_append):    /* array pos enumobj -- array pos */
            {
                sf->cur_pc = pc;
                if (js_append_enumerate(ctx, sp))
                    goto exception;
                ctx->FreeValue(*--sp);
            }
            BREAK;

        CASE(OP_copy_data_properties):    /* target source excludeList */
            {
                /* stack offsets (-1 based):
                   2 bits for target,
                   3 bits for source,
                   2 bits for exclusionList */
                int mask;

                mask = *pc++;
                sf->cur_pc = pc;
                if (JS_CopyDataProperties(ctx, sp[-1 - (mask & 3)],
                                          sp[-1 - ((mask >> 2) & 7)],
                                          sp[-1 - ((mask >> 5) & 7)], 0))
                    goto exception;
            }
            BREAK;

        CASE(OP_add):
            {
                JSValue op1, op2;
                op1 = sp[-2];
                op2 = sp[-1];
                if (likely(JSValue::both_int(op1, op2))) {
                    int64_t r;
                    r = (int64_t)op1.as_int() + op2.as_int();
                    if (unlikely((int)r != r)) {
                        sp[-2] = __JS_NewFloat64(ctx, (double)r);
                    } else {
                        sp[-2] = ctx->NewInt32(r);
                    }
                    sp--;
                } else if (JS_TAG_IS_FLOAT64(op1.tag()) ||
                           JS_TAG_IS_FLOAT64(op2.tag())) {
                    double d1, d2;
                    if (JS_TAG_IS_FLOAT64(op1.tag())) {
                        d1 = op1.as_float64();
                    } else if (op1.tag() == JS_TAG_INT) {
                        d1 = op1.as_int();
                    } else {
                        goto add_slow_case;
                    }
                    if (JS_TAG_IS_FLOAT64(op2.tag())) {
                        d2 = op2.as_float64();
                    } else if (op2.tag() == JS_TAG_INT) {
                        d2 = op2.as_int();
                    } else {
                        goto add_slow_case;
                    }
                    sp[-2] = __JS_NewFloat64(ctx, d1 + d2);
                    sp--;
                } else if (JS_IsString(op1) && JS_IsString(op2)) {
                    sp[-2] = JS_ConcatString(ctx, op1, op2);
                    sp--;
                    if (JS_IsException(sp[-1]))
                        goto exception;
                } else {
                add_slow_case:
                    sf->cur_pc = pc;
                    if (js_add_slow(ctx, sp))
                        goto exception;
                    sp--;
                }
            }
            BREAK;
        CASE(OP_add_loc):
            {
                JSValue op2;
                JSValue *pv;
                int idx;
                idx = *pc;
                pc += 1;

                op2 = sp[-1];
                pv = &var_buf[idx];
                if (likely(JSValue::both_int(*pv, op2))) {
                    int64_t r;
                    r = (int64_t)(*pv).as_int() + op2.as_int();
                    if (unlikely((int)r != r)) {
                        *pv = __JS_NewFloat64(ctx, (double)r);
                    } else {
                        *pv = ctx->NewInt32(r);
                    }
                    sp--;
                } else if (JSValue::both_float(*pv, op2)) {
                    *pv = __JS_NewFloat64(ctx, (*pv).as_float64() +
                                               op2.as_float64());
                    sp--;
                } else if ((*pv).tag() == JS_TAG_STRING &&
                           op2.tag() == JS_TAG_STRING) {
                    sp--;
                    sf->cur_pc = pc;
                    if (JS_ConcatStringInPlace(ctx, JS_VALUE_GET_STRING(*pv), op2)) {
                        ctx->FreeValue(op2);
                    } else {
                        op2 = JS_ConcatString(ctx, ctx->DupValue(*pv), op2);
                        if (JS_IsException(op2))
                            goto exception;
                        set_value(ctx, pv, op2);
                    }
                } else {
                    JSValue ops[2];
                    /* In case of exception, js_add_slow frees ops[0]
                       and ops[1], so we must duplicate *pv */
                    sf->cur_pc = pc;
                    ops[0] = ctx->DupValue(*pv);
                    ops[1] = op2;
                    sp--;
                    if (js_add_slow(ctx, ops + 2))
                        goto exception;
                    set_value(ctx, pv, ops[0]);
                }
            }
            BREAK;
        CASE(OP_sub):
            {
                JSValue op1, op2;
                op1 = sp[-2];
                op2 = sp[-1];
                if (likely(JSValue::both_int(op1, op2))) {
                    int64_t r;
                    r = (int64_t)op1.as_int() - op2.as_int();
                    if (unlikely((int)r != r)) {
                        sp[-2] = __JS_NewFloat64(ctx, (double)r);
                    } else {
                        sp[-2] = ctx->NewInt32(r);
                    }
                    sp--;
                } else if (JS_TAG_IS_FLOAT64(op1.tag()) ||
                           JS_TAG_IS_FLOAT64(op2.tag())) {
                    double d1, d2;
                    if (JS_TAG_IS_FLOAT64(op1.tag())) {
                        d1 = op1.as_float64();
                    } else if (op1.tag() == JS_TAG_INT) {
                        d1 = op1.as_int();
                    } else {
                        goto binary_arith_slow;
                    }
                    if (JS_TAG_IS_FLOAT64(op2.tag())) {
                        d2 = op2.as_float64();
                    } else if (op2.tag() == JS_TAG_INT) {
                        d2 = op2.as_int();
                    } else {
                        goto binary_arith_slow;
                    }
                    sp[-2] = __JS_NewFloat64(ctx, d1 - d2);
                    sp--;
                } else {
                    goto binary_arith_slow;
                }
            }
            BREAK;
        CASE(OP_mul):
            {
                JSValue op1, op2;
                double d;
                op1 = sp[-2];
                op2 = sp[-1];
                if (likely(JSValue::both_int(op1, op2))) {
                    int32_t v1, v2;
                    int64_t r;
                    v1 = op1.as_int();
                    v2 = op2.as_int();
                    r = (int64_t)v1 * v2;
                    if (unlikely((int)r != r)) {
                        d = (double)r;
                        goto mul_fp_res;
                    }
                    /* need to test zero case for -0 result */
                    if (unlikely(r == 0 && (v1 | v2) < 0)) {
                        d = -0.0;
                        goto mul_fp_res;
                    }
                    sp[-2] = ctx->NewInt32(r);
                    sp--;
                } else if (JS_TAG_IS_FLOAT64(op1.tag()) ||
                           JS_TAG_IS_FLOAT64(op2.tag())) {
                    double d1, d2;
                    if (JS_TAG_IS_FLOAT64(op1.tag())) {
                        d1 = op1.as_float64();
                    } else if (op1.tag() == JS_TAG_INT) {
                        d1 = op1.as_int();
                    } else {
                        goto binary_arith_slow;
                    }
                    if (JS_TAG_IS_FLOAT64(op2.tag())) {
                        d2 = op2.as_float64();
                    } else if (op2.tag() == JS_TAG_INT) {
                        d2 = op2.as_int();
                    } else {
                        goto binary_arith_slow;
                    }
                    d = d1 * d2;
                mul_fp_res:
                    sp[-2] = __JS_NewFloat64(ctx, d);
                    sp--;
                } else {
                    goto binary_arith_slow;
                }
            }
            BREAK;
        CASE(OP_div):
            {
                JSValue op1, op2;
                op1 = sp[-2];
                op2 = sp[-1];
                if (likely(JSValue::both_int(op1, op2))) {
                    int v1, v2;
                    v1 = op1.as_int();
                    v2 = op2.as_int();
                    sp[-2] = ctx->NewFloat64((double)v1 / (double)v2);
                    sp--;
                } else {
                    goto binary_arith_slow;
                }
            }
            BREAK;
        CASE(OP_mod):
            {
                JSValue op1, op2;
                op1 = sp[-2];
                op2 = sp[-1];
                if (likely(JSValue::both_int(op1, op2))) {
                    int v1, v2, r;
                    v1 = op1.as_int();
                    v2 = op2.as_int();
                    /* We must avoid v2 = 0, v1 = INT32_MIN and v2 =
                       -1 and the cases where the result is -0. */
                    if (unlikely(v1 < 0 || v2 <= 0))
                        goto binary_arith_slow;
                    r = v1 % v2;
                    sp[-2] = ctx->NewInt32(r);
                    sp--;
                } else {
                    goto binary_arith_slow;
                }
            }
            BREAK;
        CASE(OP_pow):
        binary_arith_slow:
            sf->cur_pc = pc;
            if (js_binary_arith_slow(ctx, sp, (OPCodeEnum)opcode))
                goto exception;
            sp--;
            BREAK;

        CASE(OP_plus):
            {
                JSValue op1;
                uint32_t tag;
                op1 = sp[-1];
                tag = op1.tag();
                if (tag == JS_TAG_INT || JS_TAG_IS_FLOAT64(tag)) {
                } else if (tag == JS_TAG_NULL || tag == JS_TAG_BOOL) {
                    sp[-1] = ctx->NewInt32(op1.as_int());
                } else {
                    sf->cur_pc = pc;
                    if (js_unary_arith_slow(ctx, sp, (OPCodeEnum)opcode))
                        goto exception;
                }
            }
            BREAK;
        CASE(OP_neg):
            {
                JSValue op1;
                uint32_t tag;
                int val;
                double d;
                op1 = sp[-1];
                tag = op1.tag();
                if (tag == JS_TAG_INT ||
                    tag == JS_TAG_BOOL ||
                    tag == JS_TAG_NULL) {
                    val = op1.as_int();
                    /* Note: -0 cannot be expressed as integer */
                    if (unlikely(val == 0)) {
                        d = -0.0;
                        goto neg_fp_res;
                    }
                    if (unlikely(val == INT32_MIN)) {
                        d = -(double)val;
                        goto neg_fp_res;
                    }
                    sp[-1] = ctx->NewInt32(-val);
                } else if (JS_TAG_IS_FLOAT64(tag)) {
                    d = -op1.as_float64();
                neg_fp_res:
                    sp[-1] = __JS_NewFloat64(ctx, d);
                } else {
                    sf->cur_pc = pc;
                    if (js_unary_arith_slow(ctx, sp, (OPCodeEnum)opcode))
                        goto exception;
                }
            }
            BREAK;
        CASE(OP_inc):
            {
                JSValue op1;
                int val;
                op1 = sp[-1];
                if (op1.tag() == JS_TAG_INT) {
                    val = op1.as_int();
                    if (unlikely(val == INT32_MAX))
                        goto inc_slow;
                    sp[-1] = ctx->NewInt32(val + 1);
                } else {
                inc_slow:
                    sf->cur_pc = pc;
                    if (js_unary_arith_slow(ctx, sp, (OPCodeEnum)opcode))
                        goto exception;
                }
            }
            BREAK;
        CASE(OP_dec):
            {
                JSValue op1;
                int val;
                op1 = sp[-1];
                if (op1.tag() == JS_TAG_INT) {
                    val = op1.as_int();
                    if (unlikely(val == INT32_MIN))
                        goto dec_slow;
                    sp[-1] = ctx->NewInt32(val - 1);
                } else {
                dec_slow:
                    sf->cur_pc = pc;
                    if (js_unary_arith_slow(ctx, sp, (OPCodeEnum)opcode))
                        goto exception;
                }
            }
            BREAK;
        CASE(OP_post_inc):
            {
                JSValue op1;
                int val;
                op1 = sp[-1];
                if (op1.tag() == JS_TAG_INT) {
                    val = op1.as_int();
                    if (unlikely(val == INT32_MAX))
                        goto post_inc_slow;
                    sp[0] = ctx->NewInt32(val + 1);
                } else {
                post_inc_slow:
                    sf->cur_pc = pc;
                    if (js_post_inc_slow(ctx, sp, (OPCodeEnum)opcode))
                        goto exception;
                }
                sp++;
            }
            BREAK;
        CASE(OP_post_dec):
            {
                JSValue op1;
                int val;
                op1 = sp[-1];
                if (op1.tag() == JS_TAG_INT) {
                    val = op1.as_int();
                    if (unlikely(val == INT32_MIN))
                        goto post_dec_slow;
                    sp[0] = ctx->NewInt32(val - 1);
                } else {
                post_dec_slow:
                    sf->cur_pc = pc;
                    if (js_post_inc_slow(ctx, sp, (OPCodeEnum)opcode))
                        goto exception;
                }
                sp++;
            }
            BREAK;
        CASE(OP_inc_loc):
            {
                JSValue op1;
                int val;
                int idx;
                idx = *pc;
                pc += 1;

                op1 = var_buf[idx];
                if (op1.tag() == JS_TAG_INT) {
                    val = op1.as_int();
                    if (unlikely(val == INT32_MAX))
                        goto inc_loc_slow;
                    var_buf[idx] = ctx->NewInt32(val + 1);
                } else {
                inc_loc_slow:
                    sf->cur_pc = pc;
                    /* must duplicate otherwise the variable value may
                       be destroyed before JS code accesses it */
                    op1 = ctx->DupValue(op1);
                    if (js_unary_arith_slow(ctx, &op1 + 1, OP_inc))
                        goto exception;
                    set_value(ctx, &var_buf[idx], op1);
                }
            }
            BREAK;
        CASE(OP_dec_loc):
            {
                JSValue op1;
                int val;
                int idx;
                idx = *pc;
                pc += 1;

                op1 = var_buf[idx];
                if (op1.tag() == JS_TAG_INT) {
                    val = op1.as_int();
                    if (unlikely(val == INT32_MIN))
                        goto dec_loc_slow;
                    var_buf[idx] = ctx->NewInt32(val - 1);
                } else {
                dec_loc_slow:
                    sf->cur_pc = pc;
                    /* must duplicate otherwise the variable value may
                       be destroyed before JS code accesses it */
                    op1 = ctx->DupValue(op1);
                    if (js_unary_arith_slow(ctx, &op1 + 1, OP_dec))
                        goto exception;
                    set_value(ctx, &var_buf[idx], op1);
                }
            }
            BREAK;
        CASE(OP_not):
            {
                JSValue op1;
                op1 = sp[-1];
                if (op1.tag() == JS_TAG_INT) {
                    sp[-1] = ctx->NewInt32(~op1.as_int());
                } else {
                    sf->cur_pc = pc;
                    if (js_not_slow(ctx, sp))
                        goto exception;
                }
            }
            BREAK;

        CASE(OP_shl):
            {
                JSValue op1, op2;
                op1 = sp[-2];
                op2 = sp[-1];
                if (likely(JSValue::both_int(op1, op2))) {
                    uint32_t v1, v2;
                    v1 = op1.as_int();
                    v2 = op2.as_int();
                    v2 &= 0x1f;
                    sp[-2] = ctx->NewInt32(v1 << v2);
                    sp--;
                } else {
                    sf->cur_pc = pc;
                    if (js_binary_logic_slow(ctx, sp, (OPCodeEnum)opcode))
                        goto exception;
                    sp--;
                }
            }
            BREAK;
        CASE(OP_shr):
            {
                JSValue op1, op2;
                op1 = sp[-2];
                op2 = sp[-1];
                if (likely(JSValue::both_int(op1, op2))) {
                    uint32_t v2;
                    v2 = op2.as_int();
                    v2 &= 0x1f;
                    sp[-2] = ctx->NewUint32((uint32_t)op1.as_int() >>
                                          v2);
                    sp--;
                } else {
                    sf->cur_pc = pc;
                    if (js_shr_slow(ctx, sp))
                        goto exception;
                    sp--;
                }
            }
            BREAK;
        CASE(OP_sar):
            {
                JSValue op1, op2;
                op1 = sp[-2];
                op2 = sp[-1];
                if (likely(JSValue::both_int(op1, op2))) {
                    uint32_t v2;
                    v2 = op2.as_int();
                    v2 &= 0x1f;
                    sp[-2] = ctx->NewInt32((int)op1.as_int() >> v2);
                    sp--;
                } else {
                    sf->cur_pc = pc;
                    if (js_binary_logic_slow(ctx, sp, (OPCodeEnum)opcode))
                        goto exception;
                    sp--;
                }
            }
            BREAK;
        CASE(OP_and):
            {
                JSValue op1, op2;
                op1 = sp[-2];
                op2 = sp[-1];
                if (likely(JSValue::both_int(op1, op2))) {
                    sp[-2] = ctx->NewInt32(op1.as_int() &
                                         op2.as_int());
                    sp--;
                } else {
                    sf->cur_pc = pc;
                    if (js_binary_logic_slow(ctx, sp, (OPCodeEnum)opcode))
                        goto exception;
                    sp--;
                }
            }
            BREAK;
        CASE(OP_or):
            {
                JSValue op1, op2;
                op1 = sp[-2];
                op2 = sp[-1];
                if (likely(JSValue::both_int(op1, op2))) {
                    sp[-2] = ctx->NewInt32(op1.as_int() |
                                         op2.as_int());
                    sp--;
                } else {
                    sf->cur_pc = pc;
                    if (js_binary_logic_slow(ctx, sp, (OPCodeEnum)opcode))
                        goto exception;
                    sp--;
                }
            }
            BREAK;
        CASE(OP_xor):
            {
                JSValue op1, op2;
                op1 = sp[-2];
                op2 = sp[-1];
                if (likely(JSValue::both_int(op1, op2))) {
                    sp[-2] = ctx->NewInt32(op1.as_int() ^
                                         op2.as_int());
                    sp--;
                } else {
                    sf->cur_pc = pc;
                    if (js_binary_logic_slow(ctx, sp, (OPCodeEnum)opcode))
                        goto exception;
                    sp--;
                }
            }
            BREAK;


#define OP_CMP(opcode, binary_op, slow_call)                            \
            CASE(opcode):                                               \
                {                                                       \
                JSValue op1, op2;                                       \
                op1 = sp[-2];                                           \
                op2 = sp[-1];                                           \
                if (likely(JSValue::both_int(op1, op2))) {           \
                    sp[-2] = ctx->NewBool(op1.as_int() binary_op op2.as_int()); \
                    sp--;                                               \
                } else if (JS_TAG_IS_FLOAT64(op1.tag()) ||  \
                           JS_TAG_IS_FLOAT64(op2.tag())) {  \
                    double d1, d2;                                      \
                    if (JS_TAG_IS_FLOAT64(op1.tag())) {     \
                        d1 = op1.as_float64();                 \
                    } else if (op1.tag() == JS_TAG_INT) {   \
                        d1 = op1.as_int();                     \
                    } else {                                            \
                        goto opcode ## _slow_case;                      \
                    }                                                   \
                    if (JS_TAG_IS_FLOAT64(op2.tag())) {     \
                        d2 = op2.as_float64();                 \
                    } else if (op2.tag() == JS_TAG_INT) {   \
                        d2 = op2.as_int();                     \
                    } else {                                            \
                        goto opcode ## _slow_case;                      \
                    }                                                   \
                    sp[-2] = ctx->NewBool(d1 binary_op d2);          \
                    sp--;                                               \
                } else {                                                \
                opcode ## _slow_case:                                   \
                    sf->cur_pc = pc;                                    \
                    if (slow_call)                                      \
                        goto exception;                                 \
                    sp--;                                               \
                }                                                       \
                }                                                       \
            BREAK

            OP_CMP(OP_lt, <, js_relational_slow(ctx, sp, (OPCodeEnum)opcode));
            OP_CMP(OP_lte, <=, js_relational_slow(ctx, sp, (OPCodeEnum)opcode));
            OP_CMP(OP_gt, >, js_relational_slow(ctx, sp, (OPCodeEnum)opcode));
            OP_CMP(OP_gte, >=, js_relational_slow(ctx, sp, (OPCodeEnum)opcode));

#define OP_CMP_EQ(opcode, inv)                                          \
            CASE(opcode):                                               \
                {                                                       \
                JSValue op1, op2;                                       \
                int res;                                                \
                uint32_t tag1, tag2;                                    \
                op1 = sp[-2];                                           \
                op2 = sp[-1];                                           \
                tag1 = op1.tag();                           \
                tag2 = op2.tag();                           \
                if (likely(tag1 == JS_TAG_INT)) {                       \
                    if (tag2 == JS_TAG_INT) {                           \
                        res = op1.as_int() == op2.as_int(); \
                    } else if (JS_TAG_IS_FLOAT64(tag2)) {               \
                        res = (op1.as_int() == op2.as_float64()); \
                    } else {                                            \
                        goto slow_eq ## inv;                            \
                    }                                                   \
                } else if (JS_TAG_IS_FLOAT64(tag1)) {                   \
                    if (tag2 == JS_TAG_INT) {                           \
                        res = op1.as_float64() == op2.as_int(); \
                    } else if (JS_TAG_IS_FLOAT64(tag2)) {               \
                        res = (op1.as_float64() == op2.as_float64()); \
                    } else {                                            \
                        goto slow_eq ## inv;                            \
                    }                                                   \
                } else if (tag1 == JS_TAG_OBJECT) {                     \
                    if (tag2 == JS_TAG_NULL || tag2 == JS_TAG_UNDEFINED) { \
                        JSObject *p = JS_VALUE_GET_OBJ(op1);            \
                        res = p->is_HTMLDDA;                            \
                        ctx->FreeValue(op1);                         \
                    } else if (tag2 == JS_TAG_OBJECT) {                 \
                        res = JS_VALUE_GET_OBJ(op1) == JS_VALUE_GET_OBJ(op2); \
                        ctx->FreeValue(op1);                         \
                        ctx->FreeValue(op2);                         \
                    } else {                                            \
                        goto slow_eq ## inv;                            \
                    }                                                   \
                } else if (tag1 == JS_TAG_NULL || tag1 == JS_TAG_UNDEFINED) { \
                    if (tag2 == JS_TAG_NULL || tag2 == JS_TAG_UNDEFINED) { \
                        res = TRUE;                                     \
                    } else if (tag2 == JS_TAG_OBJECT) {                 \
                        JSObject *p = JS_VALUE_GET_OBJ(op2);            \
                        res = p->is_HTMLDDA;                            \
                        ctx->FreeValue(op2);                         \
                    } else {                                            \
                        goto slow_eq ## inv;                            \
                    }                                                   \
                } else if (tag1 == JS_TAG_STRING && tag2 == JS_TAG_STRING) { \
                    res = js_string_eq(ctx, JS_VALUE_GET_STRING(op1),   \
                                       JS_VALUE_GET_STRING(op2));       \
                    ctx->FreeValue(op1);                             \
                    ctx->FreeValue(op2);                             \
                } else {                                                \
                    slow_eq ## inv:                                     \
                    sf->cur_pc = pc;                                    \
                    if (js_eq_slow(ctx, sp, inv))                       \
                        goto exception;                                 \
                    sp--;                                               \
                    goto slow_eq_done ## inv;                           \
                }                                                       \
                sp[-2] = ctx->NewBool(res ^ inv);                    \
                sp--;                                                   \
                slow_eq_done ## inv: ;                                  \
                }                                                       \
            BREAK

            OP_CMP_EQ(OP_eq, 0);
            OP_CMP_EQ(OP_neq, 1);

#define OP_CMP_STRICT_EQ(opcode, inv)                                   \
            CASE(opcode):                                               \
                {                                                       \
                JSValue op1, op2;                                       \
                int res;                                                \
                uint32_t tag1, tag2;                                    \
                op1 = sp[-2];                                           \
                op2 = sp[-1];                                           \
                tag1 = op1.tag();                           \
                tag2 = op2.tag();                           \
                if (likely(tag1 == JS_TAG_INT)) {                       \
                    if (tag2 == JS_TAG_INT) {                           \
                        res = op1.as_int() == op2.as_int(); \
                    } else if (JS_TAG_IS_FLOAT64(tag2)) {               \
                        res = (op1.as_int() == op2.as_float64()); \
                    } else {                                            \
                        ctx->FreeValue(op2);                         \
                        res = FALSE;                                    \
                    }                                                   \
                } else if (JS_TAG_IS_FLOAT64(tag1)) {                   \
                    if (tag2 == JS_TAG_INT) {                           \
                        res = op1.as_float64() == op2.as_int(); \
                    } else if (JS_TAG_IS_FLOAT64(tag2)) {               \
                        res = (op1.as_float64() == op2.as_float64()); \
                    } else {                                            \
                        ctx->FreeValue(op2);                         \
                        res = FALSE;                                    \
                    }                                                   \
                } else if (tag1 == JS_TAG_OBJECT) {                     \
                    if (tag2 == JS_TAG_OBJECT) {                        \
                        res = JS_VALUE_GET_OBJ(op1) == JS_VALUE_GET_OBJ(op2); \
                    } else {                                            \
                        res = FALSE;                                    \
                    }                                                   \
                    ctx->FreeValue(op1);                             \
                    ctx->FreeValue(op2);                             \
                } else if (tag1 == JS_TAG_NULL || tag1 == JS_TAG_UNDEFINED) { \
                    res = (tag1 == tag2);                               \
                    ctx->FreeValue(op2);                             \
                } else if (tag1 == JS_TAG_STRING && tag2 == JS_TAG_STRING) { \
                    res = js_string_eq(ctx, JS_VALUE_GET_STRING(op1),   \
                                       JS_VALUE_GET_STRING(op2));       \
                    ctx->FreeValue(op1);                             \
                    ctx->FreeValue(op2);                             \
                } else {                                                \
                    res = js_strict_eq2(ctx, op1, op2, JSStrictEqModeEnum::JS_EQ_STRICT);   \
                    ctx->FreeValue(op1);                             \
                    ctx->FreeValue(op2);                             \
                }                                                       \
                sp[-2] = ctx->NewBool(res ^ inv);                    \
                sp--;                                                   \
                }                                                       \
            BREAK

            OP_CMP_STRICT_EQ(OP_strict_eq, 0);
            OP_CMP_STRICT_EQ(OP_strict_neq, 1);

        CASE(OP_in):
            sf->cur_pc = pc;
            if (js_operator_in(ctx, sp))
                goto exception;
            sp--;
            BREAK;
        CASE(OP_private_in):
            sf->cur_pc = pc;
            if (js_operator_private_in(ctx, sp))
                goto exception;
            sp--;
            BREAK;
        CASE(OP_instanceof):
            sf->cur_pc = pc;
            if (js_operator_instanceof(ctx, sp))
                goto exception;
            sp--;
            BREAK;
        CASE(OP_typeof):
            {
                JSValue op1;
                JSAtom atom;

                op1 = sp[-1];
                atom = js_operator_typeof(ctx, op1);
                ctx->FreeValue(op1);
                sp[-1] = ctx->AtomToString(atom);
            }
            BREAK;
        CASE(OP_delete):
            sf->cur_pc = pc;
            if (js_operator_delete(ctx, sp))
                goto exception;
            sp--;
            BREAK;
        CASE(OP_delete_var):
            {
                JSAtom atom;
                int ret;

                atom = get_u32(pc);
                pc += 4;
                sf->cur_pc = pc;

                ret = JS_DeleteGlobalVar(ctx, atom);
                if (unlikely(ret < 0))
                    goto exception;
                *sp++ = ctx->NewBool(ret);
            }
            BREAK;

        CASE(OP_to_object):
            if ((sp[-1]).tag() != JS_TAG_OBJECT) {
                sf->cur_pc = pc;
                ret_val = ctx->ToObject(sp[-1]);
                if (JS_IsException(ret_val))
                    goto exception;
                ctx->FreeValue(sp[-1]);
                sp[-1] = ret_val;
            }
            BREAK;

        CASE(OP_to_propkey):
            switch ((sp[-1]).tag()) {
            case JS_TAG_INT:
            case JS_TAG_STRING:
            case JS_TAG_SYMBOL:
                break;
            default:
                sf->cur_pc = pc;
                ret_val = ctx->ToPropertyKey(sp[-1]);
                if (JS_IsException(ret_val))
                    goto exception;
                ctx->FreeValue(sp[-1]);
                sp[-1] = ret_val;
                break;
            }
            BREAK;

#if 0
        CASE(OP_to_string):
            if ((sp[-1]).tag() != JS_TAG_STRING) {
                ret_val = ctx->ToString(sp[-1]);
                if (JS_IsException(ret_val))
                    goto exception;
                ctx->FreeValue(sp[-1]);
                sp[-1] = ret_val;
            }
            BREAK;
#endif
        CASE(OP_with_get_var):
        CASE(OP_with_put_var):
        CASE(OP_with_delete_var):
        CASE(OP_with_make_ref):
        CASE(OP_with_get_ref):
            {
                JSAtom atom;
                int32_t diff;
                JSValue obj, val;
                int ret, is_with;
                atom = get_u32(pc);
                diff = get_u32(pc + 4);
                is_with = pc[8];
                pc += 9;
                sf->cur_pc = pc;

                obj = sp[-1];
                ret = ctx->HasProperty(obj, atom);
                if (unlikely(ret < 0))
                    goto exception;
                if (ret) {
                    if (is_with) {
                        ret = js_has_unscopable(ctx, obj, atom);
                        if (unlikely(ret < 0))
                            goto exception;
                        if (ret)
                            goto no_with;
                    }
                    switch (opcode) {
                    case OP_with_get_var:
                        /* in Object Environment Records, GetBindingValue() calls HasProperty() */
                        ret = ctx->HasProperty(obj, atom);
                        if (unlikely(ret <= 0)) {
                            if (ret < 0)
                                goto exception;
                            if (is_strict_mode(ctx)) {
                                ctx->ThrowReferenceErrorNotDefined(atom);
                                goto exception;
                            } 
                            val = JS_UNDEFINED;
                        } else {
                            val = ctx->GetProperty(obj, atom);
                            if (unlikely(JS_IsException(val)))
                                goto exception;
                        }
                        set_value(ctx, &sp[-1], val);
                        break;
                    case OP_with_put_var: /* used e.g. in for in/of */
                        /* in Object Environment Records, SetMutableBinding() calls HasProperty() */
                        ret = ctx->HasProperty(obj, atom);
                        if (unlikely(ret <= 0)) {
                            if (ret < 0)
                                goto exception;
                            if (is_strict_mode(ctx)) {
                                ctx->ThrowReferenceErrorNotDefined(atom);
                                goto exception;
                            } 
                        }
                        ret = ctx->SetPropertyInternal(obj, atom, sp[-2], obj,
                                                     JS_PROP_THROW_STRICT);
                        ctx->FreeValue(sp[-1]);
                        sp -= 2;
                        if (unlikely(ret < 0))
                            goto exception;
                        break;
                    case OP_with_delete_var:
                        ret = ctx->DeleteProperty(obj, atom, 0);
                        if (unlikely(ret < 0))
                            goto exception;
                        ctx->FreeValue(sp[-1]);
                        sp[-1] = ctx->NewBool(ret);
                        break;
                    case OP_with_make_ref:
                        /* produce a pair object/propname on the stack */
                        *sp++ = ctx->AtomToValue(atom);
                        break;
                    case OP_with_get_ref:
                        /* produce a pair object/method on the stack */
                        /* in Object Environment Records, GetBindingValue() calls HasProperty() */
                        ret = ctx->HasProperty(obj, atom);
                        if (unlikely(ret < 0))
                            goto exception;
                        if (!ret) {
                            val = JS_UNDEFINED;
                        } else {
                            val = ctx->GetProperty(obj, atom);
                            if (unlikely(JS_IsException(val)))
                                goto exception;
                        }
                        *sp++ = val;
                        break;
                    }
                    pc += diff - 5;
                    if (unlikely(js_poll_interrupts(ctx)))
                        goto exception;
                } else {
                no_with:
                    /* if not jumping, drop the object argument */
                    ctx->FreeValue(sp[-1]);
                    sp--;
                }
            }
            BREAK;

        CASE(OP_await):
            ret_val = ctx->NewInt32(FUNC_RET_AWAIT);
            goto done_generator;
        CASE(OP_yield):
            ret_val = ctx->NewInt32(FUNC_RET_YIELD);
            goto done_generator;
        CASE(OP_yield_star):
        CASE(OP_async_yield_star):
            ret_val = ctx->NewInt32(FUNC_RET_YIELD_STAR);
            goto done_generator;
        CASE(OP_return_async):
            ret_val = JS_UNDEFINED;
            goto done_generator;
        CASE(OP_initial_yield):
            ret_val = ctx->NewInt32(FUNC_RET_INITIAL_YIELD);
            goto done_generator;

        CASE(OP_nop):
            BREAK;
        CASE(OP_check_i32):
            {
                JSValue v = sp[-1];
                if (unlikely(v.tag() != JS_TAG_INT)) {
                    double d;
                    if (JS_TAG_IS_FLOAT64(v.tag()) &&
                        (d = v.as_float64()) >= -2147483648.0 &&
                        d <= 2147483647.0 && d == (double)(int32_t)d) {
                        /* integral float64: store it with the int tag */
                        sp[-1] = ctx->NewInt32((int32_t)d);
                    } else {
                        sf->cur_pc = pc;
                        ctx->ThrowTypeError("i32 expected");
                        goto exception;
                    }
                }
            }
            BREAK;
        CASE(OP_check_f64):
            {
                int tag = (sp[-1]).tag();
                if (unlikely(tag != JS_TAG_INT && !JS_TAG_IS_FLOAT64(tag))) {
                    sf->cur_pc = pc;
                    ctx->ThrowTypeError("f64 expected");
                    goto exception;
                }
            }
            BREAK;
        CASE(OP_add_i32):
            sp[-2] = ctx->NewInt32((int32_t)((uint32_t)(sp[-2]).as_int() +
                                                (uint32_t)(sp[-1]).as_int()));
            sp--;
            BREAK;
        CASE(OP_sub_i32):
            sp[-2] = ctx->NewInt32((int32_t)((uint32_t)(sp[-2]).as_int() -
                                                (uint32_t)(sp[-1]).as_int()));
            sp--;
            BREAK;
        CASE(OP_mul_i32):
            sp[-2] = ctx->NewInt32((int32_t)((uint32_t)(sp[-2]).as_int() *
                                                (uint32_t)(sp[-1]).as_int()));
            sp--;
            BREAK;
        CASE(OP_check_f64array):
        CASE(OP_check_i32array):
            {
                JSValue v = sp[-1];
                int cls = opcode == OP_check_f64array ? JS_CLASS_FLOAT64_ARRAY : JS_CLASS_INT32_ARRAY;
                if (unlikely(v.tag() != JS_TAG_OBJECT ||
                             JS_VALUE_GET_OBJ(v)->class_id != cls)) {
                    sf->cur_pc = pc;
                    ctx->ThrowTypeError(opcode == OP_check_f64array ?
                                        "Float64Array expected" : "Int32Array expected");
                    goto exception;
                }
            }
            BREAK;
        CASE(OP_get_el_ta):
            {
                JSObject *p;
                uint32_t idx;
                JSValue v;
                if (unlikely(sp[-2].tag() != JS_TAG_OBJECT || sp[-1].tag() != JS_TAG_INT ||
                             (JS_VALUE_GET_OBJ(sp[-2])->class_id != JS_CLASS_FLOAT64_ARRAY &&
                              JS_VALUE_GET_OBJ(sp[-2])->class_id != JS_CLASS_INT32_ARRAY))) {
                    sf->cur_pc = pc;
                    ctx->ThrowTypeError("typed array access on a wrong type");
                    goto exception;
                }
                p = JS_VALUE_GET_OBJ(sp[-2]);
                idx = sp[-1].as_int();
                if (unlikely(idx >= (uint32_t)p->u.array.count)) {
                    sf->cur_pc = pc;
                    ctx->ThrowRangeError("array index out of bounds");
                    goto exception;
                }
                if (p->class_id == JS_CLASS_FLOAT64_ARRAY)
                    v = __JS_NewFloat64(ctx, p->u.array.u.double_ptr[idx]);
                else
                    v = ctx->NewInt32(p->u.array.u.int32_ptr[idx]);
                ctx->FreeValue(sp[-2]);
                sp--;
                sp[-1] = v;
            }
            BREAK;
        CASE(OP_put_el_ta):
            {
                JSObject *p;
                uint32_t idx;
                int vtag = sp[-1].tag();
                BOOL is_f64;
                if (unlikely(sp[-3].tag() != JS_TAG_OBJECT || sp[-2].tag() != JS_TAG_INT))
                    goto put_el_ta_type_error;
                p = JS_VALUE_GET_OBJ(sp[-3]);
                is_f64 = p->class_id == JS_CLASS_FLOAT64_ARRAY;
                if (unlikely(!is_f64 && p->class_id != JS_CLASS_INT32_ARRAY))
                    goto put_el_ta_type_error;
                if (unlikely(is_f64 ? (vtag != JS_TAG_INT && !JS_TAG_IS_FLOAT64(vtag)) :
                             vtag != JS_TAG_INT)) {
                put_el_ta_type_error:
                    sf->cur_pc = pc;
                    ctx->ThrowTypeError("typed array store on a wrong type");
                    goto exception;
                }
                idx = sp[-2].as_int();
                if (unlikely(idx >= (uint32_t)p->u.array.count)) {
                    sf->cur_pc = pc;
                    ctx->ThrowRangeError("array index out of bounds");
                    goto exception;
                }
                if (unlikely(p->u.typed_array->immutable)) {
                    sf->cur_pc = pc;
                    ctx->ThrowTypeError("ArrayBuffer is immutable");
                    goto exception;
                }
                if (is_f64)
                    p->u.array.u.double_ptr[idx] = vtag == JS_TAG_INT ? (double)sp[-1].as_int() : sp[-1].as_float64();
                else
                    p->u.array.u.int32_ptr[idx] = sp[-1].as_int();
                ctx->FreeValue(sp[-3]);
                sp -= 3;
            }
            BREAK;
        CASE(OP_is_undefined_or_null):
            if ((sp[-1]).tag() == JS_TAG_UNDEFINED ||
                (sp[-1]).tag() == JS_TAG_NULL) {
                goto set_true;
            } else {
                goto free_and_set_false;
            }
#if SHORT_OPCODES
        CASE(OP_is_undefined):
            if ((sp[-1]).tag() == JS_TAG_UNDEFINED) {
                goto set_true;
            } else {
                goto free_and_set_false;
            }
        CASE(OP_is_null):
            if ((sp[-1]).tag() == JS_TAG_NULL) {
                goto set_true;
            } else {
                goto free_and_set_false;
            }
            /* XXX: could merge to a single opcode */
        CASE(OP_typeof_is_undefined):
            /* different from OP_is_undefined because of isHTMLDDA */
            if (js_operator_typeof(ctx, sp[-1]) == JS_ATOM_undefined) {
                goto free_and_set_true;
            } else {
                goto free_and_set_false;
            }
        CASE(OP_typeof_is_function):
            if (js_operator_typeof(ctx, sp[-1]) == JS_ATOM_function) {
                goto free_and_set_true;
            } else {
                goto free_and_set_false;
            }
        free_and_set_true:
            ctx->FreeValue(sp[-1]);
#endif
        set_true:
            sp[-1] = JS_TRUE;
            BREAK;
        free_and_set_false:
            ctx->FreeValue(sp[-1]);
            sp[-1] = JS_FALSE;
            BREAK;
        CASE(OP_invalid):
        DEFAULT:
            ctx->ThrowInternalError("invalid opcode: pc=%u opcode=0x%02x",
                                  (int)(pc - b->byte_code_buf - 1), opcode);
            goto exception;
        }
    }
 exception:
    if (is_backtrace_needed(ctx, rt->current_exception)) {
        /* add the backtrace information now (it is not done
           before if the exception happens in a bytecode
           operation */
        sf->cur_pc = pc;
        build_backtrace(ctx, rt->current_exception, NULL, 0, 0, 0);
    }
    if (!rt->current_exception_is_uncatchable) {
        while (sp > stack_buf) {
            JSValue val = *--sp;
            ctx->FreeValue(val);
            if (val.tag() == JS_TAG_CATCH_OFFSET) {
                int pos = val.as_int();
                if (pos == 0) {
                    /* enumerator: close it with a throw */
                    ctx->FreeValue(sp[-1]); /* drop the next method */
                    sp--;
                    ctx->IteratorClose(sp[-1], TRUE);
                } else {
                    *sp++ = rt->current_exception;
                    rt->current_exception = JS_UNINITIALIZED;
                    if (!b->pc_at(pos, &pc)) {
                        ctx->ThrowInternalError("invalid catch offset");
                        goto exception;
                    }
                    goto restart;
                }
            }
        }
    }
    ret_val = JS_EXCEPTION;
    /* the local variables are freed by the caller in the generator
       case. Hence the label 'done' should never be reached in a
       generator function. */
    if (b->func_kind != JS_FUNC_NORMAL) {
    done_generator:
        sf->cur_pc = pc;
        sf->cur_sp = sp;
    } else {
    done:
        if (unlikely(b->var_ref_count != 0)) {
            /* variable references reference the stack: must close them */
            close_var_refs(rt, b, sf);
        }
        /* free the local variables and stack */
        for(pval = local_buf; pval < sp; pval++) {
            ctx->FreeValue(*pval);
        }
        rt->call_stack_top = (uint8_t *)local_buf;
    }
    rt->current_stack_frame = sf->prev_frame;
    return ret_val;
}

#ifdef OPCODE_ASM_LABEL
#pragma GCC diagnostic pop
#endif

JSValue JSContext::Call(JSValueConst func_obj, JSValueConst this_obj, int argc, JSValueConst *argv)
{
    JSContext *ctx = this;
    return JS_CallInternal(ctx, func_obj, this_obj, JS_UNDEFINED,
                           argc, (JSValue *)argv, JS_CALL_FLAG_COPY_ARGV);
}

JSValue JS_CallFree(JSContext *ctx, JSValue func_obj, JSValueConst this_obj,
                           int argc, JSValueConst *argv)
{
    JSValue res = JS_CallInternal(ctx, func_obj, this_obj, JS_UNDEFINED,
                                  argc, (JSValue *)argv, JS_CALL_FLAG_COPY_ARGV);
    ctx->FreeValue(func_obj);
    return res;
}

/* warning: the refcount of the context is not incremented. Return
   NULL in case of exception (case of revoked proxy only) */
JSContext *JS_GetFunctionRealm(JSContext *ctx, JSValueConst func_obj)
{
    JSObject *p;
    JSContext *realm;

    if (func_obj.tag() != JS_TAG_OBJECT)
        return ctx;
    p = JS_VALUE_GET_OBJ(func_obj);
    switch(p->class_id) {
    case JS_CLASS_C_FUNCTION:
        realm = p->u.cfunc.realm;
        break;
    case JS_CLASS_BYTECODE_FUNCTION:
    case JS_CLASS_GENERATOR_FUNCTION:
    case JS_CLASS_ASYNC_FUNCTION:
    case JS_CLASS_ASYNC_GENERATOR_FUNCTION:
        {
            JSFunctionBytecode *b;
            b = p->u.func.function_bytecode;
            realm = b->realm;
        }
        break;
    case JS_CLASS_PROXY:
        {
            JSProxyData *s = (JSProxyData *)p->u.opaque;
            if (!s)
                return ctx;
            if (s->is_revoked) {
                ctx->ThrowTypeErrorRevokedProxy();
                return NULL;
            } else {
                realm = JS_GetFunctionRealm(ctx, s->target);
            }
        }
        break;
    case JS_CLASS_BOUND_FUNCTION:
        {
            JSBoundFunction *bf = p->u.bound_function;
            realm = JS_GetFunctionRealm(ctx, bf->func_obj);
        }
        break;
    default:
        realm = ctx;
        break;
    }
    return realm;
}

JSValue JSContext::CreateFromConstructor(JSValueConst ctor, int class_id)
{
    JSContext *ctx = this;
    JSValue proto, obj;
    JSContext *realm;

    if (JS_IsUndefined(ctor)) {
        proto = ctx->DupValue(ctx->class_proto[class_id]);
    } else {
        proto = ctx->GetProperty(ctor, JS_ATOM_prototype);
        if (JS_IsException(proto))
            return proto;
        if (!JS_IsObject(proto)) {
            ctx->FreeValue(proto);
            realm = JS_GetFunctionRealm(ctx, ctor);
            if (!realm)
                return JS_EXCEPTION;
            proto = ctx->DupValue(realm->class_proto[class_id]);
        }
    }
    obj = ctx->NewObjectProtoClass(proto, class_id);
    ctx->FreeValue(proto);
    return obj;
}

/* argv[] is modified if (flags & JS_CALL_FLAG_COPY_ARGV) = 0. */
static JSValue JS_CallConstructorInternal(JSContext *ctx,
                                          JSValueConst func_obj,
                                          JSValueConst new_target,
                                          int argc, JSValue *argv, int flags)
{
    JSObject *p;
    JSFunctionBytecode *b;

    if (js_poll_interrupts(ctx))
        return JS_EXCEPTION;
    flags |= JS_CALL_FLAG_CONSTRUCTOR;
    if (unlikely(func_obj.tag() != JS_TAG_OBJECT))
        goto not_a_function;
    p = JS_VALUE_GET_OBJ(func_obj);
    if (unlikely(!p->is_constructor))
        return ctx->ThrowTypeErrorNotAConstructor(func_obj);
    if (unlikely(p->class_id != JS_CLASS_BYTECODE_FUNCTION)) {
        JSClassCall *call_func;
        call_func = ctx->rt->class_array[p->class_id].call;
        if (!call_func) {
        not_a_function:
            return ctx->ThrowTypeError("not a function");
        }
        return call_func(ctx, func_obj, new_target, argc,
                         (JSValueConst *)argv, flags);
    }

    b = p->u.func.function_bytecode;
    if (b->is_derived_class_constructor) {
        return JS_CallInternal(ctx, func_obj, JS_UNDEFINED, new_target, argc, argv, flags);
    } else {
        JSValue obj, ret;
        /* legacy constructor behavior */
        obj = ctx->CreateFromConstructor(new_target, JS_CLASS_OBJECT);
        if (JS_IsException(obj))
            return JS_EXCEPTION;
        ret = JS_CallInternal(ctx, func_obj, obj, new_target, argc, argv, flags);
        if (ret.tag() == JS_TAG_OBJECT ||
            JS_IsException(ret)) {
            ctx->FreeValue(obj);
            return ret;
        } else {
            ctx->FreeValue(ret);
            return obj;
        }
    }
}

JSValue JSContext::CallConstructor2(JSValueConst func_obj, JSValueConst new_target, int argc, JSValueConst *argv)
{
    JSContext *ctx = this;
    return JS_CallConstructorInternal(ctx, func_obj, new_target,
                                      argc, (JSValue *)argv,
                                      JS_CALL_FLAG_COPY_ARGV);
}

JSValue JSContext::CallConstructor(JSValueConst func_obj, int argc, JSValueConst *argv)
{
    JSContext *ctx = this;
    return JS_CallConstructorInternal(ctx, func_obj, func_obj,
                                      argc, (JSValue *)argv,
                                      JS_CALL_FLAG_COPY_ARGV);
}

JSValue JSContext::Invoke(JSValueConst this_val, JSAtom atom, int argc, JSValueConst *argv)
{
    JSContext *ctx = this;
    JSValue func_obj;
    func_obj = ctx->GetProperty(this_val, atom);
    if (JS_IsException(func_obj))
        return func_obj;
    return JS_CallFree(ctx, func_obj, this_val, argc, argv);
}

JSValue JS_InvokeFree(JSContext *ctx, JSValue this_val, JSAtom atom,
                             int argc, JSValueConst *argv)
{
    JSValue res = ctx->Invoke(this_val, atom, argc, argv);
    ctx->FreeValue(this_val);
    return res;
}
