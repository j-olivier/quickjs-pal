/*
 * QuickJS Javascript Engine
 *
 * operators
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

/* return -1 if exception (proxy case) or TRUE/FALSE */
// TODO: should take flags to make proxy resolution and exceptions optional
int JSContext::IsArray(JSValueConst value)
{
    JSContext *context = this;
    if (jsResolveProxy(context, &value, TRUE))
        return -1;
    if (value.tag() == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(value);
        return p->class_id == JS_CLASS_ARRAY;
    } else {
        return FALSE;
    }
}

double js_pow(double a, double b)
{
    if (unlikely(!isfinite(b)) && fabs(a) == 1) {
        /* not compatible with IEEE 754 */
        return JS_FLOAT64_NAN;
    } else {
        return pow(a, b);
    }
}

JSValue JSContext::NewBigInt64(int64_t v)
{
    JSContext *context = this;
    if (v >= JS_SHORT_BIG_INT_MIN && v <= JS_SHORT_BIG_INT_MAX) {
        return __JS_NewShortBigInt(context, v);
    } else {
        JSBigInt *p;
        p = jsBigintNewSi64(context, v);
        if (!p)
            return JS_EXCEPTION;
        return JS_MKPTR(JS_TAG_BIG_INT, p);
    }
}

JSValue JSContext::NewBigUint64(uint64_t v)
{
    JSContext *context = this;
    if (v <= JS_SHORT_BIG_INT_MAX) {
        return __JS_NewShortBigInt(context, v);
    } else {
        JSBigInt *p;
        p = jsBigintNewUi64(context, v);
        if (!p)
            return JS_EXCEPTION;
        return JS_MKPTR(JS_TAG_BIG_INT, p);
    }
}

/* return NaN if bad bigint literal */
static JSValue JS_StringToBigInt(JSContext *context, JSValue value)
{
    const char *str, *p;
    size_t length;
    int flags;

    str = context->ToCStringLen(&length, value);
    context->FreeValue(value);
    if (!str)
        return JS_EXCEPTION;
    p = str;
    p += skipSpaces(p);
    if ((p - str) == length) {
        value = context->NewBigInt64(0);
    } else {
        flags = ATOD_INT_ONLY | ATOD_ACCEPT_BIN_OCT | ATOD_TYPE_BIG_INT;
        value = jsAtof(context, p, &p, 0, flags);
        p += skipSpaces(p);
        if (!JS_IsException(value)) {
            if ((p - str) != length) {
                context->FreeValue(value);
                value = JS_NAN;
            }
        }
    }
    context->FreeCString(str);
    return value;
}

JSValue JS_StringToBigIntErr(JSContext *context, JSValue value)
{
    value = JS_StringToBigInt(context, value);
    if (value.is_nan())
        return context->ThrowSyntaxError("invalid bigint literal");
    return value;
}

/* JS Numbers are not allowed */
JSValue JS_ToBigIntFree(JSContext *context, JSValue value)
{
    uint32_t tag;

 redo:
    tag = value.normTag();
    switch((int)(tag)) {
    case JS_TAG_SHORT_BIG_INT:
    case JS_TAG_BIG_INT:
        break;
    case JS_TAG_INT:
    case JS_TAG_NULL:
    case JS_TAG_UNDEFINED:
    case JS_TAG_FLOAT64:
        goto fail;
    case JS_TAG_BOOL:
        value = __JS_NewShortBigInt(context, value.as_int());
        break;
    case JS_TAG_STRING:
    case JS_TAG_STRING_ROPE:
        value = JS_StringToBigIntErr(context, value);
        if (JS_IsException(value))
            return value;
        goto redo;
    case JS_TAG_OBJECT:
        value = JS_ToPrimitiveFree(context, value, JS_HINT_NUMBER);
        if (JS_IsException(value))
            return value;
        goto redo;
    default:
    fail:
        context->FreeValue(value);
        return context->ThrowTypeError("cannot convert to bigint");
    }
    return value;
}

JSValue JS_ToBigInt(JSContext *context, JSValueConst value)
{
    return JS_ToBigIntFree(context, context->DupValue(value));
}

/* XXX: merge with JS_ToInt64Free with a specific flag ? */
/* return the value mod 2^64 */
static int JS_ToBigInt64Free(JSContext *context, int64_t *pres, JSValue value)
{
    uint64_t result;

    value = JS_ToBigIntFree(context, value);
    if (JS_IsException(value)) {
        *pres = 0;
        return -1;
    }
    if (value.tag() == JS_TAG_SHORT_BIG_INT) {
        result = value.asShortBigInt();
    } else {
        JSBigInt *p = (JSBigInt *)value.asPointer();
        result = p->tab[0];
#if JS_LIMB_BITS == 32
        if (p->length >= 2) {
            result |= (uint64_t)p->tab[1] << 32;
        } else {
            result = (jsSlimbT)result;
        }
#endif
        context->FreeValue(value);
    }
    *pres = result;
    return 0;
}

int JSContext::ToBigInt64(int64_t *pres, JSValueConst value)
{
    JSContext *context = this;
    return JS_ToBigInt64Free(context, pres, context->DupValue(value));
}

static int JS_ToBigInt128SatFree(JSContext *context, uint64_t *plow, uint64_t *phigh, JSValue value)
{
    uint64_t r0, r1;
    int returnValue;
    value = JS_ToBigIntFree(context, value);
    if (JS_IsException(value)) {
        *plow = 0;
        *phigh = 0;
        return -1;
    }
    if (value.tag() == JS_TAG_SHORT_BIG_INT) {
        r0 = value.asShortBigInt();
        r1 = -((int64_t)r0 < 0);
        returnValue = 0;
    } else {
        JSBigInt *p = (JSBigInt *)value.asPointer();
        if (p->length > 128 / JS_LIMB_BITS) {
            /* overflow */
            int is_neg = jsBigintSign(p);
            r0 = is_neg - 1;
            r1 = 0x7fffffffffffffff + is_neg;
            returnValue = 1;
        } else {
#if JS_LIMB_BITS == 32
            {
                jsLimbT tab[4];
                int i, l;
                returnValue = 0;
                l = p->length;
                for(i = 0; i < l; i++)
                    tab[i] = p->tab[i];
                if (l < 4) {
                    int is_neg = jsBigintSign(p);
                    for(i = l; i < 4; i++) {
                        tab[i] = -is_neg;
                    }
                }
                r0 = tab[0] | ((uint64_t)tab[1] << 32);
                r1 = tab[2] | ((uint64_t)tab[3] << 32);
            }
#else
            r0 = p->tab[0];
            if (p->length >= 2) {
                r1 = p->tab[1];
            } else {
                r1 = -((int64_t)r0 < 0);
            }
#endif
            returnValue = 0;
        }
        context->FreeValue(value);
    }
    *plow = r0;
    *phigh = r1;
    return returnValue;
}

/* return an exception if the result does not fit in 128 bits */
int JSContext::ToBigInt128(uint64_t *plow, uint64_t *phigh, JSValueConst value)
{
    JSContext *context = this;
    int returnValue;
    returnValue = JS_ToBigInt128SatFree(context, plow, phigh, context->DupValue(value));
    if (returnValue == 1) {
        context->ThrowRangeError("BigInt does not fit in 128 bits");
        return -1;
    }
    return returnValue;
}

/* Convert a bigint to a 128 bit signed integer with
   saturation. Return -1 if exception, 0 if OK, 1 if the value was
   clamped to 128 bits. */
int JSContext::ToBigInt128Sat(uint64_t *plow, uint64_t *phigh, JSValueConst value)
{
    JSContext *context = this;
    return JS_ToBigInt128SatFree(context, plow, phigh, context->DupValue(value));
}

JSValue JSContext::NewBigInt128(uint64_t low, uint64_t high)
{
    JSContext *context = this;
    if (high == -(low >> 63)) {
        /* fits on 64 bits */
        return context->NewBigInt64(low);
    } else {
        JSBigInt *r;
        r = jsBigintNew(context, 128 / JS_LIMB_BITS);
        if (!r)
            return JS_EXCEPTION;
#if JS_LIMB_BITS == 32
        r->tab[0] = low;
        r->tab[1] = low >> 32;
        r->tab[2] = high;
        r->tab[3] = high >> 32;
#else
        r->tab[0] = low;
        r->tab[1] = high;
#endif
        r = jsBigintNormalize(context, r);
        return JS_CompactBigInt(context, r);
    }
}

static noInline __exception int jsUnaryArithSlow(JSContext *context,
                                                     JSValue *stackPointer,
                                                     OPCodeEnum op)
{
    JSValue op1;
    int v;
    uint32_t tag;
    JSBigIntBuf buf1;
    JSBigInt *p1;

    op1 = stackPointer[-1];
    /* fast path for float64 */
    if (JS_TAG_IS_FLOAT64(op1.tag()))
        goto handleFloat64;
    op1 = JS_ToNumericFree(context, op1);
    if (JS_IsException(op1))
        goto exception;
    tag = op1.tag();
    switch((int)(tag)) {
    case JS_TAG_INT:
        {
            int64_t v64;
            v64 = op1.as_int();
            switch(op) {
            case OP_inc:
            case OP_dec:
                v = 2 * (op - OP_dec) - 1;
                v64 += v;
                break;
            case OP_plus:
                break;
            case OP_neg:
                if (v64 == 0) {
                    stackPointer[-1] = __JS_NewFloat64(context, -0.0);
                    return 0;
                } else {
                    v64 = -v64;
                }
                break;
            default:
                context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_unary_arith_slow: unhandled op (int)");
                goto exception;
            }
            stackPointer[-1] = context->NewInt64(v64);
        }
        break;
    case JS_TAG_SHORT_BIG_INT:
        {
            int64_t v;
            v = op1.asShortBigInt();
            switch(op) {
            case OP_plus:
                context->ThrowTypeError("bigint argument with unary +");
                goto exception;
            case OP_inc:
                if (v == JS_SHORT_BIG_INT_MAX)
                    goto bigintSlowCase;
                stackPointer[-1] = __JS_NewShortBigInt(context, v + 1);
                break;
            case OP_dec:
                if (v == JS_SHORT_BIG_INT_MIN)
                    goto bigintSlowCase;
                stackPointer[-1] = __JS_NewShortBigInt(context, v - 1);
                break;
            case OP_neg:
                v = op1.asShortBigInt();
                if (v == JS_SHORT_BIG_INT_MIN) {
                bigintSlowCase:
                    p1 = jsBigintSetShort(&buf1, op1);
                    goto bigintSlowCase1;
                }
                stackPointer[-1] = __JS_NewShortBigInt(context, -v);
                break;
            default:
                context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_unary_arith_slow: unhandled op (short bigint)");
                goto exception;
            }
        }
        break;
    case JS_TAG_BIG_INT:
        {
            JSBigInt *r;
            p1 = (JSBigInt *)op1.asPointer();
        bigintSlowCase1:
            switch(op) {
            case OP_plus:
                context->ThrowTypeError("bigint argument with unary +");
                context->FreeValue(op1);
                goto exception;
            case OP_inc:
            case OP_dec:
                {
                    JSBigIntBuf buf2;
                    JSBigInt *p2;
                    v = 2 * (op - OP_dec) - 1;
                    p2 = jsBigintSetSi(&buf2, v);
                    r = jsBigintAdd(context, p1, p2, 0);
                }
                break;
            case OP_neg:
                r = jsBigintNegative(context, p1);
                break;
            case OP_not:
                r = jsBigintNot(context, p1);
                break;
            default:
                context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_unary_arith_slow: unhandled op (bigint)");
                context->FreeValue(op1);
                goto exception;
            }
            context->FreeValue(op1);
            if (!r)
                goto exception;
            stackPointer[-1] = JS_CompactBigInt(context, r);
        }
        break;
    default:
    handleFloat64:
        {
            double d;
            d = op1.asFloat64();
            switch(op) {
            case OP_inc:
            case OP_dec:
                v = 2 * (op - OP_dec) - 1;
                d += v;
                break;
            case OP_plus:
                break;
            case OP_neg:
                d = -d;
                break;
            default:
                context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_unary_arith_slow: unhandled op (float64)");
                goto exception;
            }
            stackPointer[-1] = __JS_NewFloat64(context, d);
        }
        break;
    }
    return 0;
 exception:
    stackPointer[-1] = JS_UNDEFINED;
    return -1;
}


static noInline int jsNotSlow(JSContext *context, JSValue *stackPointer)
{
    JSValue op1;

    op1 = stackPointer[-1];
    op1 = JS_ToNumericFree(context, op1);
    if (JS_IsException(op1))
        goto exception;
    if (op1.tag() == JS_TAG_SHORT_BIG_INT) {
        stackPointer[-1] = __JS_NewShortBigInt(context, ~op1.asShortBigInt());
    } else if (op1.tag() == JS_TAG_BIG_INT) {
        JSBigInt *r;
        r = jsBigintNot(context, (const JSBigInt *)op1.asPointer());
        context->FreeValue(op1);
        if (!r)
            goto exception;
        stackPointer[-1] = JS_CompactBigInt(context, r);
    } else {
        int32_t v1;
        if (unlikely(JS_ToInt32Free(context, &v1, op1)))
            goto exception;
        stackPointer[-1] = context->NewInt32(~v1);
    }
    return 0;
 exception:
    stackPointer[-1] = JS_UNDEFINED;
    return -1;
}

static noInline __exception int jsBinaryArithSlow(JSContext *context, JSValue *stackPointer,
                                                      OPCodeEnum op)
{
    JSValue op1, op2;
    uint32_t tag1, tag2;
    double d1, d2;

    op1 = stackPointer[-2];
    op2 = stackPointer[-1];
    tag1 = op1.normTag();
    tag2 = op2.normTag();
    /* fast path for float operations */
    if (tag1 == JS_TAG_FLOAT64 && tag2 == JS_TAG_FLOAT64) {
        d1 = op1.asFloat64();
        d2 = op2.asFloat64();
        goto handleFloat64;
    }
    /* fast path for short big int operations */
    if (tag1 == JS_TAG_SHORT_BIG_INT && tag2 == JS_TAG_SHORT_BIG_INT) {
        jsSlimbT v1, v2;
        jsSdlimbT v;
        v1 = op1.asShortBigInt();
        v2 = op2.asShortBigInt();
        switch(op) {
        case OP_sub:
            v = (jsSdlimbT)v1 - (jsSdlimbT)v2;
            break;
        case OP_mul:
            v = (jsSdlimbT)v1 * (jsSdlimbT)v2;
            break;
        case OP_div:
            if (v2 == 0 ||
                ((jsLimbT)v1 == (jsLimbT)1 << (JS_LIMB_BITS - 1) &&
                 v2 == -1)) {
                goto slowBigInt;
            }
            stackPointer[-2] = __JS_NewShortBigInt(context, v1 / v2);
            return 0;
        case OP_mod:
            if (v2 == 0 ||
                ((jsLimbT)v1 == (jsLimbT)1 << (JS_LIMB_BITS - 1) &&
                 v2 == -1)) {
                goto slowBigInt;
            }
            stackPointer[-2] = __JS_NewShortBigInt(context, v1 % v2);
            return 0;
        case OP_pow:
            goto slowBigInt;
        default:
            context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_binary_arith_slow: unhandled op (short bigint)");
            goto exception;
        }
        if (likely(v >= JS_SHORT_BIG_INT_MIN && v <= JS_SHORT_BIG_INT_MAX)) {
            stackPointer[-2] = __JS_NewShortBigInt(context, v);
        } else {
            JSBigInt *r = jsBigintNewDi(context, v);
            if (!r)
                goto exception;
            stackPointer[-2] = JS_MKPTR(JS_TAG_BIG_INT, r);
        }
        return 0;
    }
    op1 = JS_ToNumericFree(context, op1);
    if (JS_IsException(op1)) {
        context->FreeValue(op2);
        goto exception;
    }
    op2 = JS_ToNumericFree(context, op2);
    if (JS_IsException(op2)) {
        context->FreeValue(op1);
        goto exception;
    }
    tag1 = op1.normTag();
    tag2 = op2.normTag();

    if (tag1 == JS_TAG_INT && tag2 == JS_TAG_INT) {
        int32_t v1, v2;
        int64_t v;
        v1 = op1.as_int();
        v2 = op2.as_int();
        switch(op) {
        case OP_sub:
            v = (int64_t)v1 - (int64_t)v2;
            break;
        case OP_mul:
            v = (int64_t)v1 * (int64_t)v2;
            if (v == 0 && (v1 | v2) < 0) {
                stackPointer[-2] = __JS_NewFloat64(context, -0.0);
                return 0;
            }
            break;
        case OP_div:
            stackPointer[-2] = context->NewFloat64((double)v1 / (double)v2);
            return 0;
        case OP_mod:
            if (v1 < 0 || v2 <= 0) {
                stackPointer[-2] = context->NewFloat64(fmod(v1, v2));
                return 0;
            } else {
                v = (int64_t)v1 % (int64_t)v2;
            }
            break;
        case OP_pow:
            stackPointer[-2] = context->NewFloat64(js_pow(v1, v2));
            return 0;
        default:
            context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_binary_arith_slow: unhandled op (int)");
            goto exception;
        }
        stackPointer[-2] = context->NewInt64(v);
    } else if ((tag1 == JS_TAG_SHORT_BIG_INT || tag1 == JS_TAG_BIG_INT) &&
               (tag2 == JS_TAG_SHORT_BIG_INT || tag2 == JS_TAG_BIG_INT)) {
        JSBigInt *p1, *p2, *r;
        JSBigIntBuf buf1, buf2;
    slowBigInt:
        /* bigint result */
        if (op1.tag() == JS_TAG_SHORT_BIG_INT)
            p1 = jsBigintSetShort(&buf1, op1);
        else
            p1 = (JSBigInt *)op1.asPointer();
        if (op2.tag() == JS_TAG_SHORT_BIG_INT)
            p2 = jsBigintSetShort(&buf2, op2);
        else
            p2 = (JSBigInt *)op2.asPointer();
        switch(op) {
        case OP_add:
            r = jsBigintAdd(context, p1, p2, 0);
            break;
        case OP_sub:
            r = jsBigintAdd(context, p1, p2, 1);
            break;
        case OP_mul:
            r = jsBigintMultiply(context, p1, p2);
            break;
        case OP_div:
            r = jsBigintDivrem(context, p1, p2, FALSE);
            break;
        case OP_mod:
            r = jsBigintDivrem(context, p1, p2, TRUE);
            break;
        case OP_pow:
            r = jsBigintPower(context, p1, p2);
            break;
        default:
            context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_binary_arith_slow: unhandled op (bigint)");
            r = NULL;
            break;
        }
        context->FreeValue(op1);
        context->FreeValue(op2);
        if (!r)
            goto exception;
        stackPointer[-2] = JS_CompactBigInt(context, r);
    } else {
        double dr;
        /* float64 result */
        if (JS_ToFloat64Free(context, &d1, op1)) {
            context->FreeValue(op2);
            goto exception;
        }
        if (JS_ToFloat64Free(context, &d2, op2))
            goto exception;
    handleFloat64:
        switch(op) {
        case OP_sub:
            dr = d1 - d2;
            break;
        case OP_mul:
            dr = d1 * d2;
            break;
        case OP_div:
            dr = d1 / d2;
            break;
        case OP_mod:
            dr = fmod(d1, d2);
            break;
        case OP_pow:
            dr = js_pow(d1, d2);
            break;
        default:
            context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_binary_arith_slow: unhandled op (float64)");
            goto exception;
        }
        stackPointer[-2] = __JS_NewFloat64(context, dr);
    }
    return 0;
 exception:
    stackPointer[-2] = JS_UNDEFINED;
    stackPointer[-1] = JS_UNDEFINED;
    return -1;
}

static inline BOOL tagIsString(uint32_t tag)
{
    return tag == JS_TAG_STRING || tag == JS_TAG_STRING_ROPE;
}

static noInline __exception int jsAddSlow(JSContext *context, JSValue *stackPointer)
{
    JSValue op1, op2;
    uint32_t tag1, tag2;

    op1 = stackPointer[-2];
    op2 = stackPointer[-1];

    tag1 = op1.normTag();
    tag2 = op2.normTag();
    /* fast path for float64 */
    if (tag1 == JS_TAG_FLOAT64 && tag2 == JS_TAG_FLOAT64) {
        double d1, d2;
        d1 = op1.asFloat64();
        d2 = op2.asFloat64();
        stackPointer[-2] = __JS_NewFloat64(context, d1 + d2);
        return 0;
    }
    /* fast path for short bigint */
    if (tag1 == JS_TAG_SHORT_BIG_INT && tag2 == JS_TAG_SHORT_BIG_INT) {
        jsSlimbT v1, v2;
        jsSdlimbT v;
        v1 = op1.asShortBigInt();
        v2 = op2.asShortBigInt();
        v = (jsSdlimbT)v1 + (jsSdlimbT)v2;
        if (likely(v >= JS_SHORT_BIG_INT_MIN && v <= JS_SHORT_BIG_INT_MAX)) {
            stackPointer[-2] = __JS_NewShortBigInt(context, v);
        } else {
            JSBigInt *r = jsBigintNewDi(context, v);
            if (!r)
                goto exception;
            stackPointer[-2] = JS_MKPTR(JS_TAG_BIG_INT, r);
        }
        return 0;
    }
    
    if (tag1 == JS_TAG_OBJECT || tag2 == JS_TAG_OBJECT) {
        op1 = JS_ToPrimitiveFree(context, op1, JS_HINT_NONE);
        if (JS_IsException(op1)) {
            context->FreeValue(op2);
            goto exception;
        }

        op2 = JS_ToPrimitiveFree(context, op2, JS_HINT_NONE);
        if (JS_IsException(op2)) {
            context->FreeValue(op1);
            goto exception;
        }
        tag1 = op1.normTag();
        tag2 = op2.normTag();
    }

    if (tagIsString(tag1) || tagIsString(tag2)) {
        stackPointer[-2] = JS_ConcatString(context, op1, op2);
        if (JS_IsException(stackPointer[-2]))
            goto exception;
        return 0;
    }

    op1 = JS_ToNumericFree(context, op1);
    if (JS_IsException(op1)) {
        context->FreeValue(op2);
        goto exception;
    }
    op2 = JS_ToNumericFree(context, op2);
    if (JS_IsException(op2)) {
        context->FreeValue(op1);
        goto exception;
    }
    tag1 = op1.normTag();
    tag2 = op2.normTag();

    if (tag1 == JS_TAG_INT && tag2 == JS_TAG_INT) {
        int32_t v1, v2;
        int64_t v;
        v1 = op1.as_int();
        v2 = op2.as_int();
        v = (int64_t)v1 + (int64_t)v2;
        stackPointer[-2] = context->NewInt64(v);
    } else if ((tag1 == JS_TAG_BIG_INT || tag1 == JS_TAG_SHORT_BIG_INT) &&
               (tag2 == JS_TAG_BIG_INT || tag2 == JS_TAG_SHORT_BIG_INT)) {
        JSBigInt *p1, *p2, *r;
        JSBigIntBuf buf1, buf2;
        /* bigint result */
        if (op1.tag() == JS_TAG_SHORT_BIG_INT)
            p1 = jsBigintSetShort(&buf1, op1);
        else
            p1 = (JSBigInt *)op1.asPointer();
        if (op2.tag() == JS_TAG_SHORT_BIG_INT)
            p2 = jsBigintSetShort(&buf2, op2);
        else
            p2 = (JSBigInt *)op2.asPointer();
        r = jsBigintAdd(context, p1, p2, 0);
        context->FreeValue(op1);
        context->FreeValue(op2);
        if (!r)
            goto exception;
        stackPointer[-2] = JS_CompactBigInt(context, r);
    } else {
        double d1, d2;
        /* float64 result */
        if (JS_ToFloat64Free(context, &d1, op1)) {
            context->FreeValue(op2);
            goto exception;
        }
        if (JS_ToFloat64Free(context, &d2, op2))
            goto exception;
        stackPointer[-2] = __JS_NewFloat64(context, d1 + d2);
    }
    return 0;
 exception:
    stackPointer[-2] = JS_UNDEFINED;
    stackPointer[-1] = JS_UNDEFINED;
    return -1;
}

static noInline __exception int jsBinaryLogicSlow(JSContext *context,
                                                      JSValue *stackPointer,
                                                      OPCodeEnum op)
{
    JSValue op1, op2;
    uint32_t tag1, tag2;
    uint32_t v1, v2, r;

    op1 = stackPointer[-2];
    op2 = stackPointer[-1];
    tag1 = op1.normTag();
    tag2 = op2.normTag();

    if (tag1 == JS_TAG_SHORT_BIG_INT && tag2 == JS_TAG_SHORT_BIG_INT) {
        jsSlimbT v1, v2, v;
        jsSdlimbT variableDefinition;
        v1 = op1.asShortBigInt();
        v2 = op2.asShortBigInt();
        /* bigint fast path */
        switch(op) {
        case OP_and:
            v = v1 & v2;
            break;
        case OP_or:
            v = v1 | v2;
            break;
        case OP_xor:
            v = v1 ^ v2;
            break;
        case OP_sar:
            if (v2 > (JS_LIMB_BITS - 1)) {
                goto slowBigInt;
            } else if (v2 < 0) {
                if (v2 < -(JS_LIMB_BITS - 1))
                    goto slowBigInt;
                v2 = -v2;
                goto bigintShl;
            }
        bigintSar:
            v = v1 >> v2;
            break;
        case OP_shl:
            if (v2 > (JS_LIMB_BITS - 1)) {
                goto slowBigInt;
            } else if (v2 < 0) {
                if (v2 < -(JS_LIMB_BITS - 1))
                    goto slowBigInt;
                v2 = -v2;
                goto bigintSar;
            }
        bigintShl:
            variableDefinition = (jsDlimbT)v1 << v2;
            if (likely(variableDefinition >= JS_SHORT_BIG_INT_MIN &&
                       variableDefinition <= JS_SHORT_BIG_INT_MAX)) {
                v = variableDefinition;
            } else {
                JSBigInt *r = jsBigintNewDi(context, variableDefinition);
                if (!r)
                    goto exception;
                stackPointer[-2] = JS_MKPTR(JS_TAG_BIG_INT, r);
                return 0;
            }
            break;
        default:
            context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_binary_logic_slow: unhandled op (short bigint)");
            goto exception;
        }
        stackPointer[-2] = __JS_NewShortBigInt(context, v);
        return 0;
    }
    op1 = JS_ToNumericFree(context, op1);
    if (JS_IsException(op1)) {
        context->FreeValue(op2);
        goto exception;
    }
    op2 = JS_ToNumericFree(context, op2);
    if (JS_IsException(op2)) {
        context->FreeValue(op1);
        goto exception;
    }

    tag1 = op1.tag();
    tag2 = op2.tag();
    if ((tag1 == JS_TAG_BIG_INT || tag1 == JS_TAG_SHORT_BIG_INT) &&
        (tag2 == JS_TAG_BIG_INT || tag2 == JS_TAG_SHORT_BIG_INT)) {
        JSBigInt *p1, *p2, *r;
        JSBigIntBuf buf1, buf2;
    slowBigInt:
        if (op1.tag() == JS_TAG_SHORT_BIG_INT)
            p1 = jsBigintSetShort(&buf1, op1);
        else
            p1 = (JSBigInt *)op1.asPointer();
        if (op2.tag() == JS_TAG_SHORT_BIG_INT)
            p2 = jsBigintSetShort(&buf2, op2);
        else
            p2 = (JSBigInt *)op2.asPointer();
        switch(op) {
        case OP_and:
        case OP_or:
        case OP_xor:
            r = jsBigintLogic(context, p1, p2, op);
            break;
        case OP_shl:
        case OP_sar:
            {
                jsSlimbT shift;
                shift = jsBigintGetSiSat(p2);
                if (shift > INT32_MAX)
                    shift = INT32_MAX;
                else if (shift < -INT32_MAX)
                    shift = -INT32_MAX;
                if (op == OP_sar)
                    shift = -shift;
                if (shift >= 0)
                    r = jsBigintShl(context, p1, shift);
                else
                    r = jsBigintShr(context, p1, -shift);
            }
            break;
        default:
            context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_binary_logic_slow: unhandled op (bigint)");
            r = NULL;
            break;
        }
        context->FreeValue(op1);
        context->FreeValue(op2);
        if (!r)
            goto exception;
        stackPointer[-2] = JS_CompactBigInt(context, r);
    } else {
        if (unlikely(JS_ToInt32Free(context, (int32_t *)&v1, op1))) {
            context->FreeValue(op2);
            goto exception;
        }
        if (unlikely(JS_ToInt32Free(context, (int32_t *)&v2, op2)))
            goto exception;
        switch(op) {
        case OP_shl:
            r = v1 << (v2 & 0x1f);
            break;
        case OP_sar:
            r = (int)v1 >> (v2 & 0x1f);
            break;
        case OP_and:
            r = v1 & v2;
            break;
        case OP_or:
            r = v1 | v2;
            break;
        case OP_xor:
            r = v1 ^ v2;
            break;
        default:
            context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_binary_logic_slow: unhandled op (int32)");
            goto exception;
        }
        stackPointer[-2] = context->NewInt32(r);
    }
    return 0;
 exception:
    stackPointer[-2] = JS_UNDEFINED;
    stackPointer[-1] = JS_UNDEFINED;
    return -1;
}

/* op1 must be a bigint or int. */
static JSBigInt *JS_ToBigIntBuf(JSContext *context, JSBigIntBuf *buf1,
                                JSValue op1)
{
    JSBigInt *p1;
    
    switch(op1.tag()) {
    case JS_TAG_INT:
        p1 = jsBigintSetSi(buf1, op1.as_int());
        break;
    case JS_TAG_SHORT_BIG_INT:
        p1 = jsBigintSetShort(buf1, op1);
        break;
    case JS_TAG_BIG_INT:
        p1 = (JSBigInt *)op1.asPointer();
        break;
    default:
        context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "JS_ToBigIntBuf: unhandled tag");
        return NULL;
    }
    return p1;
}

/* op1 and op2 must be numeric types and at least one must be a
   bigint. No exception is generated. */
static int jsCompareBigint(JSContext *context, OPCodeEnum op,
                             JSValue op1, JSValue op2)
{
    int result, value, tag1, tag2;
    JSBigIntBuf buf1, buf2;
    JSBigInt *p1, *p2;
    
    tag1 = op1.normTag();
    tag2 = op2.normTag();
    if ((tag1 == JS_TAG_SHORT_BIG_INT || tag1 == JS_TAG_INT) &&
        (tag2 == JS_TAG_SHORT_BIG_INT || tag2 == JS_TAG_INT)) {
        /* fast path */
        jsSlimbT v1, v2;
        if (tag1 == JS_TAG_INT)
            v1 = op1.as_int();
        else
            v1 = op1.asShortBigInt();
        if (tag2 == JS_TAG_INT)
            v2 = op2.as_int();
        else
            v2 = op2.asShortBigInt();
        value = (v1 > v2) - (v1 < v2);
    } else {
        if (tag1 == JS_TAG_FLOAT64) {
            p2 = JS_ToBigIntBuf(context, &buf2, op2);
            if (!p2)
                goto unordered;
            value = jsBigintFloat64Compare(context, p2, op1.asFloat64());
            if (value == 2)
                goto unordered;
            value = -value;
        } else if (tag2 == JS_TAG_FLOAT64) {
            p1 = JS_ToBigIntBuf(context, &buf1, op1);
            if (!p1)
                goto unordered;
            value = jsBigintFloat64Compare(context, p1, op2.asFloat64());
            if (value == 2) {
            unordered:
                context->FreeValue(op1);
                context->FreeValue(op2);
                return FALSE;
            }
        } else {
            p1 = JS_ToBigIntBuf(context, &buf1, op1);
            p2 = JS_ToBigIntBuf(context, &buf2, op2);
            if (!p1 || !p2)
                goto unordered;
            value = jsBigintCompare(context, p1, p2);
        }
        context->FreeValue(op1);
        context->FreeValue(op2);
    }

    switch(op) {
    case OP_lt:
        result = value < 0;
        break;
    case OP_lte:
        result = value <= 0;
        break;
    case OP_gt:
        result = value > 0;
        break;
    case OP_gte:
        result = value >= 0;
        break;
    case OP_eq:
        result = value == 0;
        break;
    default:
        context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_compare_bigint: unhandled op");
        return FALSE;
    }
    return result;
}

static noInline int jsRelationalSlow(JSContext *context, JSValue *stackPointer,
                                        OPCodeEnum op)
{
    JSValue op1, op2;
    int result;
    uint32_t tag1, tag2;

    op1 = stackPointer[-2];
    op2 = stackPointer[-1];
    tag1 = op1.normTag();
    tag2 = op2.normTag();
    op1 = JS_ToPrimitiveFree(context, op1, JS_HINT_NUMBER);
    if (JS_IsException(op1)) {
        context->FreeValue(op2);
        goto exception;
    }
    op2 = JS_ToPrimitiveFree(context, op2, JS_HINT_NUMBER);
    if (JS_IsException(op2)) {
        context->FreeValue(op1);
        goto exception;
    }
    tag1 = op1.normTag();
    tag2 = op2.normTag();

    if (tagIsString(tag1) && tagIsString(tag2)) {
        if (tag1 == JS_TAG_STRING && tag2 == JS_TAG_STRING) {
            result = jsStringCompare(context, JS_VALUE_GET_STRING(op1),
                                    JS_VALUE_GET_STRING(op2));
        } else {
            result = jsStringRopeCompare(context, op1, op2, FALSE);
        }
        switch(op) {
        case OP_lt:
            result = (result < 0);
            break;
        case OP_lte:
            result = (result <= 0);
            break;
        case OP_gt:
            result = (result > 0);
            break;
        default:
        case OP_gte:
            result = (result >= 0);
            break;
        }
        context->FreeValue(op1);
        context->FreeValue(op2);
    } else if ((tag1 <= JS_TAG_NULL || tag1 == JS_TAG_FLOAT64) &&
               (tag2 <= JS_TAG_NULL || tag2 == JS_TAG_FLOAT64)) {
        /* fast path for float64/int */
        goto float64Compare;
    } else {
        if ((((tag1 == JS_TAG_BIG_INT || tag1 == JS_TAG_SHORT_BIG_INT) &&
              tagIsString(tag2)) ||
             ((tag2 == JS_TAG_BIG_INT || tag2 == JS_TAG_SHORT_BIG_INT) &&
              tagIsString(tag1)))) {
            if (tagIsString(tag1)) {
                op1 = JS_StringToBigInt(context, op1);
                if (op1.tag() != JS_TAG_BIG_INT &&
                    op1.tag() != JS_TAG_SHORT_BIG_INT)
                    goto invalidBigintString;
            }
            if (tagIsString(tag2)) {
                op2 = JS_StringToBigInt(context, op2);
                if (op2.tag() != JS_TAG_BIG_INT &&
                    op2.tag() != JS_TAG_SHORT_BIG_INT) {
                invalidBigintString:
                    context->FreeValue(op1);
                    context->FreeValue(op2);
                    result = FALSE;
                    goto done;
                }
            }
        } else {
            op1 = JS_ToNumericFree(context, op1);
            if (JS_IsException(op1)) {
                context->FreeValue(op2);
                goto exception;
            }
            op2 = JS_ToNumericFree(context, op2);
            if (JS_IsException(op2)) {
                context->FreeValue(op1);
                goto exception;
            }
        }

        tag1 = op1.normTag();
        tag2 = op2.normTag();

        if (tag1 == JS_TAG_BIG_INT || tag1 == JS_TAG_SHORT_BIG_INT ||
            tag2 == JS_TAG_BIG_INT || tag2 == JS_TAG_SHORT_BIG_INT) {
            result = jsCompareBigint(context, op, op1, op2);
            if (context->runtime->HasFatalError())
                goto exception;
        } else {
            double d1, d2;

        float64Compare:
            /* can use floating point comparison */
            if (tag1 == JS_TAG_FLOAT64) {
                d1 = op1.asFloat64();
            } else {
                d1 = op1.as_int();
            }
            if (tag2 == JS_TAG_FLOAT64) {
                d2 = op2.asFloat64();
            } else {
                d2 = op2.as_int();
            }
            switch(op) {
            case OP_lt:
                result = (d1 < d2); /* if NaN return false */
                break;
            case OP_lte:
                result = (d1 <= d2); /* if NaN return false */
                break;
            case OP_gt:
                result = (d1 > d2); /* if NaN return false */
                break;
            default:
            case OP_gte:
                result = (d1 >= d2); /* if NaN return false */
                break;
            }
        }
    }
 done:
    stackPointer[-2] = context->NewBool(result);
    return 0;
 exception:
    stackPointer[-2] = JS_UNDEFINED;
    stackPointer[-1] = JS_UNDEFINED;
    return -1;
}

static BOOL tagIsNumber(uint32_t tag)
{
    return (tag == JS_TAG_INT || 
            tag == JS_TAG_FLOAT64 ||
            tag == JS_TAG_BIG_INT || tag == JS_TAG_SHORT_BIG_INT);
}

static noInline __exception int jsEqSlow(JSContext *context, JSValue *stackPointer,
                                            BOOL is_neq)
{
    JSValue op1, op2;
    int result;
    uint32_t tag1, tag2;

    op1 = stackPointer[-2];
    op2 = stackPointer[-1];
 redo:
    tag1 = op1.normTag();
    tag2 = op2.normTag();
    if (tagIsNumber(tag1) && tagIsNumber(tag2)) {
        if (tag1 == JS_TAG_INT && tag2 == JS_TAG_INT) {
            result = op1.as_int() == op2.as_int();
        } else if ((tag1 == JS_TAG_FLOAT64 &&
                    (tag2 == JS_TAG_INT || tag2 == JS_TAG_FLOAT64)) ||
                   (tag2 == JS_TAG_FLOAT64 &&
                    (tag1 == JS_TAG_INT || tag1 == JS_TAG_FLOAT64))) {
            double d1, d2;
            if (tag1 == JS_TAG_FLOAT64) {
                d1 = op1.asFloat64();
            } else {
                d1 = op1.as_int();
            }
            if (tag2 == JS_TAG_FLOAT64) {
                d2 = op2.asFloat64();
            } else {
                d2 = op2.as_int();
            }
            result = (d1 == d2);
        } else {
            result = jsCompareBigint(context, OP_eq, op1, op2);
            if (context->runtime->HasFatalError())
                goto exception;
        }
    } else if (tag1 == tag2) {
        result = jsStrictEq2(context, op1, op2, JSStrictEqModeEnum::JS_EQ_STRICT);
        context->FreeValue(op1);
        context->FreeValue(op2);
    } else if ((tag1 == JS_TAG_NULL && tag2 == JS_TAG_UNDEFINED) ||
               (tag2 == JS_TAG_NULL && tag1 == JS_TAG_UNDEFINED)) {
        result = TRUE;
    } else if (tagIsString(tag1) && tagIsString(tag2)) {
        /* needed when comparing strings and ropes */
        result = jsStrictEq2(context, op1, op2, JSStrictEqModeEnum::JS_EQ_STRICT);
        context->FreeValue(op1);
        context->FreeValue(op2);
    } else if ((tagIsString(tag1) && tagIsNumber(tag2)) ||
               (tagIsString(tag2) && tagIsNumber(tag1))) {

        if (tag1 == JS_TAG_BIG_INT || tag1 == JS_TAG_SHORT_BIG_INT ||
            tag2 == JS_TAG_BIG_INT || tag2 == JS_TAG_SHORT_BIG_INT) {
            if (tagIsString(tag1)) {
                op1 = JS_StringToBigInt(context, op1);
                if (op1.tag() != JS_TAG_BIG_INT &&
                    op1.tag() != JS_TAG_SHORT_BIG_INT)
                    goto invalidBigintString;
            }
            if (tagIsString(tag2)) {
                op2 = JS_StringToBigInt(context, op2);
                if (op2.tag() != JS_TAG_BIG_INT &&
                    op2.tag() != JS_TAG_SHORT_BIG_INT ) {
                invalidBigintString:
                    context->FreeValue(op1);
                    context->FreeValue(op2);
                    result = FALSE;
                    goto done;
                }
            }
        } else {
            op1 = JS_ToNumericFree(context, op1);
            if (JS_IsException(op1)) {
                context->FreeValue(op2);
                goto exception;
            }
            op2 = JS_ToNumericFree(context, op2);
            if (JS_IsException(op2)) {
                context->FreeValue(op1);
                goto exception;
            }
        }
        result = jsStrictEq2(context, op1, op2, JSStrictEqModeEnum::JS_EQ_STRICT);
        context->FreeValue(op1);
        context->FreeValue(op2);
    } else if (tag1 == JS_TAG_BOOL) {
        op1 = context->NewInt32(op1.as_int());
        goto redo;
    } else if (tag2 == JS_TAG_BOOL) {
        op2 = context->NewInt32(op2.as_int());
        goto redo;
    } else if ((tag1 == JS_TAG_OBJECT &&
                (tagIsNumber(tag2) || tagIsString(tag2) || tag2 == JS_TAG_SYMBOL)) ||
               (tag2 == JS_TAG_OBJECT &&
                (tagIsNumber(tag1) || tagIsString(tag1) || tag1 == JS_TAG_SYMBOL))) {
        op1 = JS_ToPrimitiveFree(context, op1, JS_HINT_NONE);
        if (JS_IsException(op1)) {
            context->FreeValue(op2);
            goto exception;
        }
        op2 = JS_ToPrimitiveFree(context, op2, JS_HINT_NONE);
        if (JS_IsException(op2)) {
            context->FreeValue(op1);
            goto exception;
        }
        goto redo;
    } else {
        /* IsHTMLDDA object is equivalent to undefined for '==' and '!=' */
        if ((JS_IsHTMLDDA(context, op1) &&
             (tag2 == JS_TAG_NULL || tag2 == JS_TAG_UNDEFINED)) ||
            (JS_IsHTMLDDA(context, op2) &&
             (tag1 == JS_TAG_NULL || tag1 == JS_TAG_UNDEFINED))) {
            result = TRUE;
        } else {
            result = FALSE;
        }
        context->FreeValue(op1);
        context->FreeValue(op2);
    }
 done:
    stackPointer[-2] = context->NewBool(result ^ is_neq);
    return 0;
 exception:
    stackPointer[-2] = JS_UNDEFINED;
    stackPointer[-1] = JS_UNDEFINED;
    return -1;
}

static noInline int jsShrSlow(JSContext *context, JSValue *stackPointer)
{
    JSValue op1, op2;
    uint32_t v1, v2, r;

    op1 = stackPointer[-2];
    op2 = stackPointer[-1];
    op1 = JS_ToNumericFree(context, op1);
    if (JS_IsException(op1)) {
        context->FreeValue(op2);
        goto exception;
    }
    op2 = JS_ToNumericFree(context, op2);
    if (JS_IsException(op2)) {
        context->FreeValue(op1);
        goto exception;
    }
    if (op1.tag() == JS_TAG_BIG_INT ||
        op1.tag() == JS_TAG_SHORT_BIG_INT ||
        op2.tag() == JS_TAG_BIG_INT ||
        op2.tag() == JS_TAG_SHORT_BIG_INT) {
        context->ThrowTypeError("bigint operands are forbidden for >>>");
        context->FreeValue(op1);
        context->FreeValue(op2);
        goto exception;
    }
    /* cannot give an exception */
    JS_ToUint32Free(context, &v1, op1);
    JS_ToUint32Free(context, &v2, op2);
    r = v1 >> (v2 & 0x1f);
    stackPointer[-2] = context->NewUint32(r);
    return 0;
 exception:
    stackPointer[-2] = JS_UNDEFINED;
    stackPointer[-1] = JS_UNDEFINED;
    return -1;
}

BOOL jsStrictEq2(JSContext *context, JSValueConst op1, JSValueConst op2,
                          JSStrictEqModeEnum eqMode)
{
    BOOL result;
    int tag1, tag2;
    double d1, d2;

    tag1 = op1.normTag();
    tag2 = op2.normTag();
    switch(tag1) {
    case JS_TAG_BOOL:
        if (tag1 != tag2) {
            result = FALSE;
        } else {
            result = op1.as_int() == op2.as_int();
        }
        break;
    case JS_TAG_NULL:
    case JS_TAG_UNDEFINED:
        result = (tag1 == tag2);
        break;
    case JS_TAG_STRING:
    case JS_TAG_STRING_ROPE:
        {
            if (!tagIsString(tag2)) {
                result = FALSE;
            } else if (tag1 == JS_TAG_STRING && tag2 == JS_TAG_STRING) {
                result = jsStringEq(context, JS_VALUE_GET_STRING(op1),
                                   JS_VALUE_GET_STRING(op2));
            } else {
                result = (jsStringRopeCompare(context, op1, op2, TRUE) == 0);
            }
        }
        break;
    case JS_TAG_SYMBOL:
        {
            JSAtomStruct *p1, *p2;
            if (tag1 != tag2) {
                result = FALSE;
            } else {
                p1 = (JSAtomStruct *)op1.asPointer();
                p2 = (JSAtomStruct *)op2.asPointer();
                result = (p1 == p2);
            }
        }
        break;
    case JS_TAG_OBJECT:
        if (tag1 != tag2)
            result = FALSE;
        else
            result = JS_VALUE_GET_OBJ(op1) == JS_VALUE_GET_OBJ(op2);
        break;
    case JS_TAG_INT:
        d1 = op1.as_int();
        if (tag2 == JS_TAG_INT) {
            d2 = op2.as_int();
            goto numberTest;
        } else if (tag2 == JS_TAG_FLOAT64) {
            d2 = op2.asFloat64();
            goto numberTest;
        } else {
            result = FALSE;
        }
        break;
    case JS_TAG_FLOAT64:
        d1 = op1.asFloat64();
        if (tag2 == JS_TAG_FLOAT64) {
            d2 = op2.asFloat64();
        } else if (tag2 == JS_TAG_INT) {
            d2 = op2.as_int();
        } else {
            result = FALSE;
            break;
        }
    numberTest:
        if (unlikely(eqMode >= JSStrictEqModeEnum::JS_EQ_SAME_VALUE)) {
            JSFloat64Union u1, u2;
            /* NaN is not always normalized, so this test is necessary */
            if (isnan(d1) || isnan(d2)) {
                result = isnan(d1) == isnan(d2);
            } else if (eqMode == JSStrictEqModeEnum::JS_EQ_SAME_VALUE_ZERO) {
                result = (d1 == d2); /* +0 == -0 */
            } else {
                u1.d = d1;
                u2.d = d2;
                result = (u1.u64 == u2.u64); /* +0 != -0 */
            }
        } else {
            result = (d1 == d2); /* if NaN return false and +0 == -0 */
        }
        break;
    case JS_TAG_SHORT_BIG_INT:
    case JS_TAG_BIG_INT:
        {
            JSBigIntBuf buf1, buf2;
            JSBigInt *p1, *p2;

            if (tag2 != JS_TAG_SHORT_BIG_INT &&
                tag2 != JS_TAG_BIG_INT) {
                result = FALSE;
                break;
            }
            
            if (op1.tag() == JS_TAG_SHORT_BIG_INT)
                p1 = jsBigintSetShort(&buf1, op1);
            else
                p1 = (JSBigInt *)op1.asPointer();
            if (op2.tag() == JS_TAG_SHORT_BIG_INT)
                p2 = jsBigintSetShort(&buf2, op2);
            else
                p2 = (JSBigInt *)op2.asPointer();
            result = (jsBigintCompare(context, p1, p2) == 0);
        }
        break;
    default:
        result = FALSE;
        break;
    }
    return result;
}

static BOOL jsStrictEq(JSContext *context, JSValueConst op1, JSValueConst op2)
{
    return jsStrictEq2(context, op1, op2, JSStrictEqModeEnum::JS_EQ_STRICT);
}

BOOL JSContext::StrictEq(JSValueConst op1, JSValueConst op2)
{
    JSContext *context = this;
    return jsStrictEq(context, op1, op2);
}

BOOL jsSameValue(JSContext *context, JSValueConst op1, JSValueConst op2)
{
    return jsStrictEq2(context, op1, op2, JSStrictEqModeEnum::JS_EQ_SAME_VALUE);
}

BOOL JSContext::SameValue(JSValueConst op1, JSValueConst op2)
{
    JSContext *context = this;
    return jsSameValue(context, op1, op2);
}

BOOL jsSameValueZero(JSContext *context, JSValueConst op1, JSValueConst op2)
{
    return jsStrictEq2(context, op1, op2, JSStrictEqModeEnum::JS_EQ_SAME_VALUE_ZERO);
}

BOOL JSContext::SameValueZero(JSValueConst op1, JSValueConst op2)
{
    JSContext *context = this;
    return jsSameValueZero(context, op1, op2);
}

static __exception int jsOperatorIn(JSContext *context, JSValue *stackPointer)
{
    JSValue op1, op2;
    JSAtom atom;
    int returnValue;

    op1 = stackPointer[-2];
    op2 = stackPointer[-1];

    if (op2.tag() != JS_TAG_OBJECT) {
        context->ThrowTypeError("invalid 'in' operand");
        return -1;
    }
    atom = context->ValueToAtom(op1);
    if (unlikely(atom == JS_ATOM_NULL))
        return -1;
    returnValue = context->HasProperty(op2, atom);
    context->FreeAtom(atom);
    if (returnValue < 0)
        return -1;
    context->FreeValue(op1);
    context->FreeValue(op2);
    stackPointer[-2] = context->NewBool(returnValue);
    return 0;
}

static __exception int jsOperatorPrivateIn(JSContext *context, JSValue *stackPointer)
{
    JSValue op1, op2;
    int returnValue;

    op1 = stackPointer[-2]; /* object */
    op2 = stackPointer[-1]; /* field name or method function */

    if (op1.tag() != JS_TAG_OBJECT) {
        context->ThrowTypeError("invalid 'in' operand");
        return -1;
    }
    if (JS_IsObject(op2)) {
        /* method: use the brand */
        returnValue = JS_CheckBrand(context, op1, op2);
        if (returnValue < 0)
            return -1;
    } else {
        JSAtom atom;
        JSObject *p;
        JSShapeProperty *shapeProperty;
        JSProperty *propertySlot;
        /* field */
        atom = context->ValueToAtom(op2);
        if (unlikely(atom == JS_ATOM_NULL))
            return -1;
        p = JS_VALUE_GET_OBJ(op1);
        shapeProperty = findOwnProperty(&propertySlot, p, atom);
        context->FreeAtom(atom);
        returnValue = (shapeProperty != NULL);
    }
    context->FreeValue(op1);
    context->FreeValue(op2);
    stackPointer[-2] = context->NewBool(returnValue);
    return 0;
}

static __exception int jsHasUnscopable(JSContext *context, JSValueConst object,
                                         JSAtom atom)
{
    JSValue array, value;
    int returnValue;

    array = context->GetProperty(object, JS_ATOM_Symbol_unscopables);
    if (JS_IsException(array))
        return -1;
    returnValue = 0;
    if (JS_IsObject(array)) {
        value = context->GetProperty(array, atom);
        returnValue = JS_ToBoolFree(context, value);
    }
    context->FreeValue(array);
    return returnValue;
}

static __exception int jsOperatorInstanceof(JSContext *context, JSValue *stackPointer)
{
    JSValue op1, op2;
    BOOL returnValue;

    op1 = stackPointer[-2];
    op2 = stackPointer[-1];
    returnValue = context->IsInstanceOf(op1, op2);
    if (returnValue < 0)
        return returnValue;
    context->FreeValue(op1);
    context->FreeValue(op2);
    stackPointer[-2] = context->NewBool(returnValue);
    return 0;
}

static __exception int jsOperatorTypeof(JSContext *context, JSValueConst op1)
{
    JSAtom atom;
    uint32_t tag;

    tag = op1.normTag();
    switch((int)(tag)) {
    case JS_TAG_SHORT_BIG_INT:
    case JS_TAG_BIG_INT:
        atom = JS_ATOM_bigint;
        break;
    case JS_TAG_INT:
    case JS_TAG_FLOAT64:
        atom = JS_ATOM_number;
        break;
    case JS_TAG_UNDEFINED:
        atom = JS_ATOM_undefined;
        break;
    case JS_TAG_BOOL:
        atom = JS_ATOM_boolean;
        break;
    case JS_TAG_STRING:
    case JS_TAG_STRING_ROPE:
        atom = JS_ATOM_string;
        break;
    case JS_TAG_OBJECT:
        {
            JSObject *p;
            p = JS_VALUE_GET_OBJ(op1);
            if (unlikely(p->is_HTMLDDA))
                atom = JS_ATOM_undefined;
            else if (JS_IsFunction(context, op1))
                atom = JS_ATOM_function;
            else
                goto obj_type;
        }
        break;
    case JS_TAG_NULL:
    obj_type:
        atom = JS_ATOM_object;
        break;
    case JS_TAG_SYMBOL:
        atom = JS_ATOM_symbol;
        break;
    default:
        atom = JS_ATOM_unknown;
        break;
    }
    return atom;
}

static __exception int jsOperatorDelete(JSContext *context, JSValue *stackPointer)
{
    JSValue op1, op2;
    JSAtom atom;
    int returnValue;

    op1 = stackPointer[-2];
    op2 = stackPointer[-1];
    atom = context->ValueToAtom(op2);
    if (unlikely(atom == JS_ATOM_NULL))
        return -1;
    returnValue = context->DeleteProperty(op1, atom, JS_PROP_THROW_STRICT);
    context->FreeAtom(atom);
    if (unlikely(returnValue < 0))
        return -1;
    context->FreeValue(op1);
    context->FreeValue(op2);
    stackPointer[-2] = context->NewBool(returnValue);
    return 0;
}
