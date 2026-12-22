/*
 * QuickJS Javascript Engine
 *
 * exceptions and errors
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

JSValue JS_GetGlobalObject(JSContext *ctx)
{
    return ctx->DupValue(ctx->global_obj);
}

/* WARNING: obj is freed */
JSValue JSContext::Throw(JSValue obj)
{
    JSContext *ctx = this;
    JSRuntime *rt = ctx->rt;
    ctx->FreeValue(rt->current_exception);
    rt->current_exception = obj;
    rt->current_exception_is_uncatchable = FALSE;
    return JS_EXCEPTION;
}

/* return the pending exception (cannot be called twice). */
JSValue JSContext::GetException()
{
    JSContext *ctx = this;
    JSValue val;
    JSRuntime *rt = ctx->rt;
    val = rt->current_exception;
    rt->current_exception = JS_UNINITIALIZED;
    return val;
}

JS_BOOL JSContext::HasException()
{
    JSContext *ctx = this;
    return !JS_IsUninitialized(ctx->rt->current_exception);
}

static void dbuf_put_leb128(DynBuf *s, uint32_t v)
{
    uint32_t a;
    for(;;) {
        a = v & 0x7f;
        v >>= 7;
        if (v != 0) {
            dbuf_putc(s, a | 0x80);
        } else {
            dbuf_putc(s, a);
            break;
        }
    }
}

static void dbuf_put_sleb128(DynBuf *s, int32_t v1)
{
    uint32_t v = v1;
    dbuf_put_leb128(s, (2 * v) ^ -(v >> 31));
}

static int get_leb128(uint32_t *pval, const uint8_t *buf,
                      const uint8_t *buf_end)
{
    const uint8_t *ptr = buf;
    uint32_t v, a, i;
    v = 0;
    for(i = 0; i < 5; i++) {
        if (unlikely(ptr >= buf_end))
            break;
        a = *ptr++;
        v |= (a & 0x7f) << (i * 7);
        if (!(a & 0x80)) {
            *pval = v;
            return ptr - buf;
        }
    }
    *pval = 0;
    return -1;
}

static int get_sleb128(int32_t *pval, const uint8_t *buf,
                       const uint8_t *buf_end)
{
    int ret;
    uint32_t val;
    ret = get_leb128(&val, buf, buf_end);
    if (ret < 0) {
        *pval = 0;
        return -1;
    }
    *pval = (val >> 1) ^ -(val & 1);
    return ret;
}

/* use pc_value = -1 to get the position of the function definition */
static int find_line_num_buf(const uint8_t *buf, size_t len,
                             uint32_t pc_value, int *pcol_num)
{
    const uint8_t *p_end, *p;
    int new_line_num, line_num, pc, v, ret, new_col_num, col_num;
    uint32_t val;
    unsigned int op;

    if (!buf)
        goto fail; /* function was stripped */

    p = buf;
    p_end = p + len;

    /* get the function line and column numbers */
    ret = get_leb128(&val, p, p_end);
    if (ret < 0)
        goto fail;
    p += ret;
    line_num = val + 1;

    ret = get_leb128(&val, p, p_end);
    if (ret < 0)
        goto fail;
    p += ret;
    col_num = val + 1;

    if (pc_value != -1) {
        pc = 0;
        while (p < p_end) {
            op = *p++;
            if (op == 0) {
                ret = get_leb128(&val, p, p_end);
                if (ret < 0)
                    goto fail;
                pc += val;
                p += ret;
                ret = get_sleb128(&v, p, p_end);
                if (ret < 0)
                    goto fail;
                p += ret;
                new_line_num = line_num + v;
            } else {
                op -= PC2LINE_OP_FIRST;
                pc += (op / PC2LINE_RANGE);
                new_line_num = line_num + (op % PC2LINE_RANGE) + PC2LINE_BASE;
            }
            ret = get_sleb128(&v, p, p_end);
            if (ret < 0)
                goto fail;
            p += ret;
            new_col_num = col_num + v;
            
            if (pc_value < pc)
                goto done;
            line_num = new_line_num;
            col_num = new_col_num;
        }
    }
 done:
    *pcol_num = col_num;
    return line_num;
 fail:
    *pcol_num = 0;
    return 0;
}

static int find_line_num(JSContext *ctx, JSFunctionBytecode *b,
                         uint32_t pc_value, int *pcol_num)
{
    if (!b->has_debug) {
        *pcol_num = 0;
        return 0;
    }
    return find_line_num_buf(b->debug.pc2line_buf, b->debug.pc2line_len, pc_value, pcol_num);
}

/* return a string property without executing arbitrary JS code (used
   when dumping the stack trace or in debug print). */
static const char *get_prop_string(JSContext *ctx, JSValueConst obj, JSAtom prop)
{
    JSObject *p;
    JSProperty *pr;
    JSShapeProperty *prs;
    JSValueConst val;

    if (obj.tag() != JS_TAG_OBJECT)
        return NULL;
    p = JS_VALUE_GET_OBJ(obj);
    prs = find_own_property(&pr, p, prop);
    if (!prs) {
        /* we look at one level in the prototype to handle the 'name'
           field of the Error objects */
        p = p->shape->proto;
        if (!p)
            return NULL;
        prs = find_own_property(&pr, p, prop);
        if (!prs)
            return NULL;
    }
    
    if ((prs->flags & JS_PROP_TMASK) != JS_PROP_NORMAL)
        return NULL;
    val = pr->u.value;
    if (val.tag() != JS_TAG_STRING)
        return NULL;
    return ctx->ToCString(val);
}


/* if filename != NULL, an additional level is added with the filename
   and line number information (used for parse error). */
void build_backtrace(JSContext *ctx, JSValueConst error_val,
                            const char *filename, int line_num, int col_num,
                            int backtrace_flags)
{
    JSStackFrame *sf;
    JSValue str, error_obj;
    DynBuf dbuf;
    const char *func_name_str;
    const char *str1;
    JSObject *p;

    if (!JS_IsObject(error_val))
        return; /* protection in the out of memory case */

    /* hold a reference: the allocations below can raise an out of memory,
       which frees the current exception, aliased by error_obj in the call
       sites passing rt->current_exception */
    error_obj = ctx->DupValue(error_val);
    
    js_dbuf_init(ctx, &dbuf);
    if (filename) {
        dbuf_printf(&dbuf, "    at %s", filename);
        if (line_num != -1)
            dbuf_printf(&dbuf, ":%d:%d", line_num, col_num);
        dbuf_putc(&dbuf, '\n');
        str = ctx->NewString(CString::FromNul(filename, CSTRING_MAX_LEN));
        if (JS_IsException(str))
            goto done;
        /* Note: SpiderMonkey does that, could update once there is a standard */
        if (ctx->DefinePropertyValue(error_obj, JS_ATOM_fileName, str,
                                   JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0 ||
            ctx->DefinePropertyValue(error_obj, JS_ATOM_lineNumber, ctx->NewInt32(line_num),
                                   JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0 ||
            ctx->DefinePropertyValue(error_obj, JS_ATOM_columnNumber, ctx->NewInt32(col_num),
                                   JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0) {
            goto done;
        }
    }
    for(sf = ctx->rt->current_stack_frame; sf != NULL; sf = sf->prev_frame) {
        if (sf->js_mode & JS_MODE_BACKTRACE_BARRIER)
            break;
        if (backtrace_flags & JS_BACKTRACE_FLAG_SKIP_FIRST_LEVEL) {
            backtrace_flags &= ~JS_BACKTRACE_FLAG_SKIP_FIRST_LEVEL;
            continue;
        }
        func_name_str = get_prop_string(ctx, sf->cur_func, JS_ATOM_name);
        if (!func_name_str || func_name_str[0] == '\0')
            str1 = "<anonymous>";
        else
            str1 = func_name_str;
        dbuf_printf(&dbuf, "    at %s", str1);
        ctx->FreeCString(func_name_str);

        p = JS_VALUE_GET_OBJ(sf->cur_func);
        if (js_class_has_bytecode(p->class_id)) {
            JSFunctionBytecode *b;
            const char *atom_str;
            int line_num1, col_num1;

            b = p->u.func.function_bytecode;
            if (b->has_debug) {
                int off = b->pc_offset(sf->cur_pc);
                line_num1 = off > 0 ? find_line_num(ctx, b, off - 1, &col_num1) : 0;
                atom_str = ctx->AtomToCString(b->debug.filename);
                dbuf_printf(&dbuf, " (%s",
                            atom_str ? atom_str : "<null>");
                ctx->FreeCString(atom_str);
                if (line_num1 != 0)
                    dbuf_printf(&dbuf, ":%d:%d", line_num1, col_num1);
                dbuf_putc(&dbuf, ')');
            }
        } else {
            dbuf_printf(&dbuf, " (native)");
        }
        dbuf_putc(&dbuf, '\n');
    }
    dbuf_putc(&dbuf, '\0');
    if (dbuf_error(&dbuf))
        str = JS_NULL;
    else
        str = ctx->NewString(CString::FromNul((const char *)dbuf.buf, dbuf.size));
    dbuf_free(&dbuf);
    if (ctx->IsError(error_obj)) {
        p = JS_VALUE_GET_OBJ(error_obj);
        ctx->FreeValue(p->u.object_data);
        p->u.object_data = str;
    } else {
        ctx->DefinePropertyValue(error_obj, JS_ATOM_stack, str,
                               JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
    }
 done:
    ctx->FreeValue(error_obj);
}

/* Note: it is important that no exception is returned by this function */
static BOOL is_backtrace_needed(JSContext *ctx, JSValueConst obj)
{
    JSObject *p;
    if (obj.tag() != JS_TAG_OBJECT)
        return FALSE;
    p = JS_VALUE_GET_OBJ(obj);
    if (p->class_id != JS_CLASS_ERROR)
        return FALSE;
    if (!JS_IsUndefined(p->u.object_data))
        return FALSE;
    return TRUE;
}

JSValue JSContext::NewError()
{
    JSContext *ctx = this;
    return ctx->NewObjectClass(JS_CLASS_ERROR);
}

JSValue JSContext::ThrowError2(JSErrorEnum error_num, const char *fmt, va_list ap, BOOL add_backtrace)
{
    JSContext *ctx = this;
    char buf[256];
    JSValue obj, ret;

    vsnprintf(buf, sizeof(buf), fmt, ap);
    obj = ctx->NewObjectProtoClass(ctx->native_error_proto[error_num],
                                 JS_CLASS_ERROR);
    if (unlikely(JS_IsException(obj))) {
        /* out of memory: throw JS_NULL to avoid recursing */
        obj = JS_NULL;
    } else {
        ctx->DefinePropertyValue(obj, JS_ATOM_message,
                               ctx->NewString(CString::FromArray(buf)),
                               JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
        if (add_backtrace) {
            build_backtrace(ctx, obj, NULL, 0, 0, 0);
        }
    }
    ret = ctx->Throw(obj);
    return ret;
}

JSValue JSContext::ThrowError(JSErrorEnum error_num, const char *fmt, va_list ap)
{
    JSContext *ctx = this;
    JSRuntime *rt = ctx->rt;
    JSStackFrame *sf;
    BOOL add_backtrace;

    /* the backtrace is added later if called from a bytecode function */
    sf = rt->current_stack_frame;
    add_backtrace = !rt->in_out_of_memory &&
        (!sf || (JS_GetFunctionBytecode(sf->cur_func) == NULL));
    return ctx->ThrowError2(error_num, fmt, ap, add_backtrace);
}

JSValue JSContext::ThrowSyntaxError(const char *fmt, ...)
{
    JSContext *ctx = this;
    JSValue val;
    va_list ap;

    va_start(ap, fmt);
    val = ctx->ThrowError(JS_SYNTAX_ERROR, fmt, ap);
    va_end(ap);
    return val;
}

JSValue JSContext::ThrowTypeError(const char *fmt, ...)
{
    JSContext *ctx = this;
    JSValue val;
    va_list ap;

    va_start(ap, fmt);
    val = ctx->ThrowError(JS_TYPE_ERROR, fmt, ap);
    va_end(ap);
    return val;
}

int JSContext::ThrowTypeErrorOrFalse(int flags, const char *fmt, ...)
{
    JSContext *ctx = this;
    va_list ap;

    if ((flags & JS_PROP_THROW) ||
        ((flags & JS_PROP_THROW_STRICT) && is_strict_mode(ctx))) {
        va_start(ap, fmt);
        ctx->ThrowError(JS_TYPE_ERROR, fmt, ap);
        va_end(ap);
        return -1;
    } else {
        return FALSE;
    }
}

/* %s is replaced by the name of 'atom'. */
JSValue JSContext::ThrowTypeErrorAtom(const char *fmt, JSAtom atom)
{
    char buf[ATOM_GET_STR_BUF_SIZE];
    return ThrowTypeError(fmt, JS_AtomGetStr(this, buf, sizeof(buf), atom));
}

JSValue JSContext::ThrowSyntaxErrorAtom(const char *fmt, JSAtom atom)
{
    char buf[ATOM_GET_STR_BUF_SIZE];
    return ThrowSyntaxError(fmt, JS_AtomGetStr(this, buf, sizeof(buf), atom));
}

int JSContext::ThrowTypeErrorReadOnly(int flags, JSAtom atom)
{
    JSContext *ctx = this;
    if ((flags & JS_PROP_THROW) ||
        ((flags & JS_PROP_THROW_STRICT) && is_strict_mode(ctx))) {
        ctx->ThrowTypeErrorAtom("'%s' is read-only", atom);
        return -1;
    } else {
        return FALSE;
    }
}

JSValue JSContext::ThrowReferenceError(const char *fmt, ...)
{
    JSContext *ctx = this;
    JSValue val;
    va_list ap;

    va_start(ap, fmt);
    val = ctx->ThrowError(JS_REFERENCE_ERROR, fmt, ap);
    va_end(ap);
    return val;
}

JSValue JSContext::ThrowRangeError(const char *fmt, ...)
{
    JSContext *ctx = this;
    JSValue val;
    va_list ap;

    va_start(ap, fmt);
    val = ctx->ThrowError(JS_RANGE_ERROR, fmt, ap);
    va_end(ap);
    return val;
}

JSValue JSContext::ThrowInternalError(const char *fmt, ...)
{
    JSContext *ctx = this;
    JSValue val;
    va_list ap;

    va_start(ap, fmt);
    val = ctx->ThrowError(JS_INTERNAL_ERROR, fmt, ap);
    va_end(ap);
    return val;
}

JSValue JSContext::ThrowOutOfMemory()
{
    JSContext *ctx = this;
    JSRuntime *rt = ctx->rt;
    if (!rt->in_out_of_memory) {
        rt->in_out_of_memory = TRUE;
        ctx->ThrowInternalError("out of memory");
        rt->in_out_of_memory = FALSE;
    }
    return JS_EXCEPTION;
}

JSValue JSContext::ThrowStackOverflow()
{
    JSContext *ctx = this;
    return ctx->ThrowInternalError("stack overflow");
}

JSValue JSContext::ThrowTypeErrorNotAnObject()
{
    JSContext *ctx = this;
    return ctx->ThrowTypeError("not an object");
}

JSValue JSContext::ThrowTypeErrorNotAConstructor(JSValueConst func_obj)
{
    JSContext *ctx = this;
    const char *name;
    if (!JS_IsFunction(ctx, func_obj))
        goto fail;
    name = get_prop_string(ctx, func_obj, JS_ATOM_name);
    if (!name) {
    fail:
        return ctx->ThrowTypeError("not a constructor");
    }
    ctx->ThrowTypeError("%s is not a constructor", name);
    ctx->FreeCString(name);
    return JS_EXCEPTION;
}

JSValue JSContext::ThrowTypeErrorNotASymbol()
{
    JSContext *ctx = this;
    return ctx->ThrowTypeError("not a symbol");
}

JSValue JSContext::ThrowReferenceErrorNotDefined(JSAtom name)
{
    JSContext *ctx = this;
    char buf[ATOM_GET_STR_BUF_SIZE];
    return ctx->ThrowReferenceError("'%s' is not defined",
                                  JS_AtomGetStr(ctx, buf, sizeof(buf), name));
}

JSValue JSContext::ThrowReferenceErrorUninitialized(JSAtom name)
{
    JSContext *ctx = this;
    char buf[ATOM_GET_STR_BUF_SIZE];
    return ctx->ThrowReferenceError("%s is not initialized",
                                  name == JS_ATOM_NULL ? "lexical variable" :
                                  JS_AtomGetStr(ctx, buf, sizeof(buf), name));
}

JSValue JSContext::ThrowReferenceErrorUninitialized2(JSFunctionBytecode *b, int idx, BOOL is_ref)
{
    JSContext *ctx = this;
    JSAtom atom = JS_ATOM_NULL;
    if (is_ref) {
        atom = b->closure_var[idx].var_name;
    } else {
        /* not present if the function is stripped and contains no eval() */
        if (b->vardefs)
            atom = b->vardefs[b->arg_count + idx].var_name;
    }
    return ctx->ThrowReferenceErrorUninitialized(atom);
}

JSValue JSContext::ThrowTypeErrorInvalidClass(int class_id)
{
    JSContext *ctx = this;
    JSRuntime *rt = ctx->rt;
    JSAtom name;
    name = rt->class_array[class_id].class_name;
    return ctx->ThrowTypeErrorAtom("%s object expected", name);
}

void JSContext::ThrowInterrupted()
{
    JSContext *ctx = this;
    ctx->ThrowInternalError("interrupted");
    ctx->SetUncatchableException(TRUE);
}

void JSRuntime::RecordFatalError(int32_t code, const char *fmt, va_list ap)
{
    JSRuntime *rt = this;
    vsnprintf(rt->fatal_error_msg, sizeof(rt->fatal_error_msg), fmt, ap);
    rt->fatal_error = TRUE;
    rt->fatal_error_code = code;
}

void JSRuntime::ThrowFatalError(int32_t code, const char *fmt, ...)
{
    JSRuntime *rt = this;
    va_list ap;

    va_start(ap, fmt);
    rt->RecordFatalError(code, fmt, ap);
    va_end(ap);
}

JSValue JSContext::ThrowFatalError(int32_t code, const char *fmt, ...)
{
    JSContext *ctx = this;
    JSRuntime *rt = ctx->rt;
    va_list ap;

    va_start(ap, fmt);
    rt->RecordFatalError(code, fmt, ap);
    va_end(ap);
    ctx->ThrowInternalError("%s", rt->fatal_error_msg);
    /* a script try/catch must not catch a fatal engine error and keep running. */
    ctx->SetUncatchableException(TRUE);
    return JS_EXCEPTION;
}

JS_BOOL JSRuntime::HasFatalError()
{
    JSRuntime *rt = this;
    return rt->fatal_error;
}

int32_t JSRuntime::GetFatalErrorCode()
{
    JSRuntime *rt = this;
    return rt->fatal_error_code;
}

const char *JSRuntime::GetFatalErrorMessage()
{
    JSRuntime *rt = this;
    return rt->fatal_error_msg;
}

no_inline __exception int __js_poll_interrupts(JSContext *ctx)
{
    JSRuntime *rt = ctx->rt;
    ctx->interrupt_counter = JS_INTERRUPT_COUNTER_INIT;
    if (rt->interrupt_handler) {
        if (rt->interrupt_handler(rt, rt->interrupt_opaque)) {
            ctx->ThrowInterrupted();
            return -1;
        }
    }
    return 0;
}

