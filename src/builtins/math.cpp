/*
 * QuickJS Javascript Engine
 *
 * Math
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* Math */

/* precondition: a and b are not NaN */
static double jsFmin(double a, double b)
{
    if (a == 0 && b == 0) {
        JSFloat64Union a1, b1;
        a1.d = a;
        b1.d = b;
        a1.u64 |= b1.u64;
        return a1.d;
    } else {
        return fmin(a, b);
    }
}

/* precondition: a and b are not NaN */
static double jsFmax(double a, double b)
{
    if (a == 0 && b == 0) {
        JSFloat64Union a1, b1;
        a1.d = a;
        b1.d = b;
        a1.u64 &= b1.u64;
        return a1.d;
    } else {
        return fmax(a, b);
    }
}

static JSValue jsMathMinimumMaximum(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues, int magic)
{
    BOOL isMaximum = magic;
    double r, a;
    int i;
    uint32_t tag;

    if (unlikely(argumentCount == 0)) {
        return __JS_NewFloat64(context, isMaximum ? -1.0 / 0.0 : 1.0 / 0.0);
    }

    tag = argumentValues[0].tag();
    if (tag == JS_TAG_INT) {
        int a1, r1 = argumentValues[0].as_int();
        for(i = 1; i < argumentCount; i++) {
            tag = argumentValues[i].tag();
            if (tag != JS_TAG_INT) {
                r = r1;
                goto genericCase;
            }
            a1 = argumentValues[i].as_int();
            if (isMaximum)
                r1 = maximumInt(r1, a1);
            else
                r1 = minimumInt(r1, a1);

        }
        return context->NewInt32(r1);
    } else {
        if (context->ToFloat64(&r, argumentValues[0]))
            return JS_EXCEPTION;
        i = 1;
    genericCase:
        while (i < argumentCount) {
            if (context->ToFloat64(&a, argumentValues[i]))
                return JS_EXCEPTION;
            if (!isnan(r)) {
                if (isnan(a)) {
                    r = a;
                } else {
                    if (isMaximum)
                        r = jsFmax(r, a);
                    else
                        r = jsFmin(r, a);
                }
            }
            i++;
        }
        return context->NewFloat64(r);
    }
}

static double js_math_sign(double a)
{
    if (isnan(a) || a == 0.0)
        return a;
    if (a < 0)
        return -1;
    else
        return 1;
}

static double js_math_round(double a)
{
    JSFloat64Union u;
    uint64_t fracMask, one;
    unsigned int e, s;

    u.d = a;
    e = (u.u64 >> 52) & 0x7ff;
    if (e < 1023) {
        /* abs(a) < 1 */
        if (e == (1023 - 1) && u.u64 != 0xbfe0000000000000) {
            /* abs(a) > 0.5 or a = 0.5: return +/-1.0 */
            u.u64 = (u.u64 & ((uint64_t)1 << 63)) | ((uint64_t)1023 << 52);
        } else {
            /* return +/-0.0 */
            u.u64 &= (uint64_t)1 << 63;
        }
    } else if (e < (1023 + 52)) {
        s = u.u64 >> 63;
        one = (uint64_t)1 << (52 - (e - 1023));
        fracMask = one - 1;
        u.u64 += (one >> 1) - s;
        u.u64 &= ~fracMask; /* truncate to an integer */
    }
    /* otherwise: abs(a) >= 2^52, or NaN, +/-Infinity: no change */
    return u.d;
}

static JSValue jsMathHypot(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    double r, a;
    int i;

    r = 0;
    if (argumentCount > 0) {
        if (context->ToFloat64(&r, argumentValues[0]))
            return JS_EXCEPTION;
        if (argumentCount == 1) {
            r = fabs(r);
        } else {
            /* use the built-in function to minimize precision loss */
            for (i = 1; i < argumentCount; i++) {
                if (context->ToFloat64(&a, argumentValues[i]))
                    return JS_EXCEPTION;
                r = hypot(r, a);
            }
        }
    }
    return context->NewFloat64(r);
}

static double js_math_f16round(double a)
{
    return fromfp16(tofp16(a));
}

static double js_math_fround(double a)
{
    return (float)a;
}

static JSValue jsMathImul(JSContext *context, JSValueConst thisValue,
                            int argumentCount, JSValueConst *argumentValues)
{
    uint32_t a, b, c;
    int32_t d;

    if (context->ToUint32(&a, argumentValues[0]))
        return JS_EXCEPTION;
    if (context->ToUint32(&b, argumentValues[1]))
        return JS_EXCEPTION;
    c = a * b;
    memcpy(&d, &c, sizeof(d));
    return context->NewInt32(d);
}

static JSValue jsMathClz32(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    uint32_t a, r;

    if (context->ToUint32(&a, argumentValues[0]))
        return JS_EXCEPTION;
    if (a == 0)
        r = 32;
    else
        r = clz32(a);
    return context->NewInt32(r);
}

enum class SumPreciseStateEnum {
    SUM_PRECISE_STATE_FINITE,
    SUM_PRECISE_STATE_INFINITY,
    SUM_PRECISE_STATE_MINUS_INFINITY, /* must be after SUM_PRECISE_STATE_INFINITY */
    SUM_PRECISE_STATE_NAN, /* must be after SUM_PRECISE_STATE_MINUS_INFINITY */
};

#define SP_LIMB_BITS 56
#define SP_RND_BITS (SP_LIMB_BITS - 53)
/* we add one extra limb to avoid having to test for overflows during the sum */
#define SUM_PRECISE_ACC_LEN 39

#define SUM_PRECISE_COUNTER_INIT 126

typedef struct {
    SumPreciseStateEnum state;
    uint32_t counter;
    int nLimbs; /* 'acc' contains n_limbs and is not necessarily
                    acc[n_limb - 1] may be 0. 0 indicates minus zero
                    result when state = SumPreciseStateEnum::SUM_PRECISE_STATE_FINITE */
    int64_t acc[SUM_PRECISE_ACC_LEN];
} SumPreciseState;

static void sumPreciseInitialize(SumPreciseState *s)
{
    memset(s->acc, 0, sizeof(s->acc));
    s->state = SumPreciseStateEnum::SUM_PRECISE_STATE_FINITE;
    s->counter = SUM_PRECISE_COUNTER_INIT;
    s->nLimbs = 0;
}

static void sumPreciseRenorm(SumPreciseState *s)
{
    int64_t v, carry;
    int i;
    
    carry = 0;
    for(i = 0; i < s->nLimbs; i++) {
        v = s->acc[i] + carry;
        s->acc[i] = v & (((uint64_t)1 << SP_LIMB_BITS) - 1);
        carry = v >> SP_LIMB_BITS;
    }
    /* we add a failsafe but it should be never reached in a
       reasonnable amount of time */
    if (carry != 0 && s->nLimbs < SUM_PRECISE_ACC_LEN)
        s->acc[s->nLimbs++] = carry;
}

static void sumPreciseAdd(SumPreciseState *s, double d)
{
    uint64_t a, m, a0, a1;
    int sgn, e, p;
    unsigned int shift;
    
    a = float64AsUint64(d);
    sgn = a >> 63;
    e = (a >> 52) & ((1 << 11) - 1);
    m = a & (((uint64_t)1 << 52) - 1);
    if (unlikely(e == 2047)) {
        if (m == 0) {
            /* +/- infinity */
            if (s->state == SumPreciseStateEnum::SUM_PRECISE_STATE_NAN ||
                (s->state == SumPreciseStateEnum::SUM_PRECISE_STATE_MINUS_INFINITY && !sgn) ||
                (s->state == SumPreciseStateEnum::SUM_PRECISE_STATE_INFINITY && sgn)) {
                s->state = SumPreciseStateEnum::SUM_PRECISE_STATE_NAN;
            } else {
                s->state = (SumPreciseStateEnum)((int)SumPreciseStateEnum::SUM_PRECISE_STATE_INFINITY + sgn);
            }
        } else {
            /* NaN */
            s->state = SumPreciseStateEnum::SUM_PRECISE_STATE_NAN;
        }
    } else if (e == 0) {
        if (likely(m == 0)) {
            /* zero */
            if (s->nLimbs == 0 && !sgn)
                s->nLimbs = 1;
        } else {
            /* subnormal */
            p = 0;
            shift = 0;
            goto add;
        }
    } else {
        /* Note: we sum even if state != SumPreciseStateEnum::SUM_PRECISE_STATE_FINITE to
           avoid tests */
        m |= (uint64_t)1 << 52;
        shift = e - 1;
        /* 'p' is the position of a0 in acc. The division is normally
           implementation as a multiplication by the compiler. */
        p = shift / SP_LIMB_BITS;
        shift %= SP_LIMB_BITS;
    add:
        a0 = (m << shift) & (((uint64_t)1 << SP_LIMB_BITS) - 1);
        a1 = m >> (SP_LIMB_BITS - shift);
        if (!sgn) {
            s->acc[p] += a0;
            s->acc[p + 1] += a1;
        } else {
            s->acc[p] -= a0;
            s->acc[p + 1] -= a1;
        }
        s->nLimbs = maximumInt(s->nLimbs, p + 2);

        if (unlikely(--s->counter == 0)) {
            s->counter = SUM_PRECISE_COUNTER_INIT;
            sumPreciseRenorm(s);
        }
    }
}

static double sumPreciseGetResult(SumPreciseState *s)
{
    int n, shift, e, p, is_neg;
    uint64_t m, addend;
        
    if (s->state != SumPreciseStateEnum::SUM_PRECISE_STATE_FINITE) {
        switch(s->state) {
        default:
        case SumPreciseStateEnum::SUM_PRECISE_STATE_INFINITY:
            return INFINITY;
        case SumPreciseStateEnum::SUM_PRECISE_STATE_MINUS_INFINITY:
            return -INFINITY;
        case SumPreciseStateEnum::SUM_PRECISE_STATE_NAN:
            return NAN;
        }
    }

    sumPreciseRenorm(s);

    /* extract the sign and absolute value */
#if 0
    {
        int i;
        printf("len=%d:", s->nLimbs);
        for(i = s->nLimbs - 1; i >= 0; i--)
            printf(" %014lx", s->acc[i]);
        printf("\n");
    }
#endif
    n = s->nLimbs;
    /* minus zero result */
    if (n == 0)
        return -0.0;
    
    /* normalize */
    while (n > 0 && s->acc[n - 1] == 0)
        n--;
    /* zero result. The spec tells it is always positive in the finite case */
    if (n == 0)
        return 0.0;
    is_neg = (s->acc[n - 1] < 0);
    if (is_neg) {
        uint64_t v, carry;
        int i;
        /* negate */
        /* XXX: do it only when needed */
        carry = 1;
        for(i = 0; i < n - 1; i++) {
            v = (((uint64_t)1 << SP_LIMB_BITS) - 1) - s->acc[i] + carry;
            carry = v >> SP_LIMB_BITS;
            s->acc[i] = v & (((uint64_t)1 << SP_LIMB_BITS) - 1);
        }
        s->acc[n - 1] = -s->acc[n - 1] + carry - 1;
        while (n > 1 && s->acc[n - 1] == 0)
            n--;
    }
    /* subnormal case */
    if (n == 1 && s->acc[0] < ((uint64_t)1 << 52))
        return uint64AsFloat64(((uint64_t)is_neg << 63) | s->acc[0]); 
    /* normal case */
    e = n * SP_LIMB_BITS;
    p = n - 1;
    m = s->acc[p];
    shift = clz64(m) - (64 - SP_LIMB_BITS);
    e = e - shift - 52;
    if (shift != 0) {
        m <<= shift;
        if (p > 0) {
            int shift1;
            uint64_t nz;
            p--;
            shift1 = SP_LIMB_BITS - shift;
            nz = s->acc[p] & (((uint64_t)1 << shift1) - 1);
            m = m | (s->acc[p] >> shift1) | (nz != 0);
        }
    }
    if ((m & ((1 << SP_RND_BITS) - 1)) == (1 << (SP_RND_BITS - 1))) {
        /* see if the LSB part is non zero for the final rounding  */
        while (p > 0) {
            p--;
            if (s->acc[p] != 0) {
                m |= 1;
                break;
            }
        }
    }
    /* rounding to nearest with ties to even */
    addend = (1 << (SP_RND_BITS - 1)) - 1 + ((m >> SP_RND_BITS) & 1);
    m = (m + addend) >> SP_RND_BITS;
    /* handle overflow in the rounding */
    if (m == ((uint64_t)1 << 53))
        e++;
    if (unlikely(e >= 2047)) {
        /* infinity */
        return uint64AsFloat64(((uint64_t)is_neg << 63) | ((uint64_t)2047 << 52));
    } else {
        m &= (((uint64_t)1 << 52) - 1);
        return uint64AsFloat64(((uint64_t)is_neg << 63) | ((uint64_t)e << 52) | m);
    }
}

static JSValue js_math_sumPrecise(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    JSValue iterator, next, item, returnValue;
    uint32_t tag;
    int done;
    double d;
    SumPreciseState sS, *s = &sS;

    iterator = context->GetIterator(argumentValues[0], FALSE);
    if (JS_IsException(iterator))
        return JS_EXCEPTION;
    returnValue = JS_EXCEPTION;
    next = context->GetProperty(iterator, JS_ATOM_next);
    if (JS_IsException(next))
        goto fail;
    sumPreciseInitialize(s);
    for (;;) {
        item = context->IteratorNext(iterator, next, &done);
        if (JS_IsException(item))
            goto fail;
        if (done)
            break;
        tag = item.tag();
        if (JS_TAG_IS_FLOAT64(tag)) {
            d = item.asFloat64();
        } else if (tag == JS_TAG_INT) {
            d = item.as_int();
        } else {
            context->FreeValue(item);
            context->ThrowTypeError("not a number");
            context->IteratorClose(iterator, TRUE);
            goto fail;
        }
        sumPreciseAdd(s, d);
    }
    returnValue = __JS_NewFloat64(context, sumPreciseGetResult(s));
fail:
    context->FreeValue(iterator);
    context->FreeValue(next);
    return returnValue;
}

/* xorshift* random number generator by Marsaglia */
static uint64_t xorshift64star(uint64_t *pstate)
{
    uint64_t x;
    x = *pstate;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    *pstate = x;
    return x * 0x2545F4914F6CDD1D;
}

void jsRandomInitialize(JSContext *context)
{
    JSPalTime tv;
    jspal_get_time(context->runtime->pal, &tv);
    context->randomState = ((int64_t)tv.tv_sec * 1000000) + tv.tv_usec;
    /* the state must be non zero */
    if (context->randomState == 0)
        context->randomState = 1;
}

static JSValue jsMathRandom(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues)
{
    JSFloat64Union u;
    uint64_t v;

    v = xorshift64star(&context->randomState);
    /* 1.0 <= u.d < 2 */
    u.u64 = ((uint64_t)0x3ff << 52) | (v >> 12);
    return __JS_NewFloat64(context, u.d - 1.0);
}

static const JSCFunctionListEntry jsMathFunctions[] = {
    JS_CFUNC_MAGIC_DEF("min", 2, jsMathMinimumMaximum, 0 ),
    JS_CFUNC_MAGIC_DEF("max", 2, jsMathMinimumMaximum, 1 ),
    JS_CFUNC_SPECIAL_DEF("abs", 1, f_f, fabs ),
    JS_CFUNC_SPECIAL_DEF("floor", 1, f_f, floor ),
    JS_CFUNC_SPECIAL_DEF("ceil", 1, f_f, ceil ),
    JS_CFUNC_SPECIAL_DEF("round", 1, f_f, js_math_round ),
    JS_CFUNC_SPECIAL_DEF("sqrt", 1, f_f, sqrt ),

    JS_CFUNC_SPECIAL_DEF("acos", 1, f_f, acos ),
    JS_CFUNC_SPECIAL_DEF("asin", 1, f_f, asin ),
    JS_CFUNC_SPECIAL_DEF("atan", 1, f_f, atan ),
    JS_CFUNC_SPECIAL_DEF("atan2", 2, f_f_f, atan2 ),
    JS_CFUNC_SPECIAL_DEF("cos", 1, f_f, cos ),
    JS_CFUNC_SPECIAL_DEF("exp", 1, f_f, exp ),
    JS_CFUNC_SPECIAL_DEF("log", 1, f_f, log ),
    JS_CFUNC_SPECIAL_DEF("pow", 2, f_f_f, js_pow ),
    JS_CFUNC_SPECIAL_DEF("sin", 1, f_f, sin ),
    JS_CFUNC_SPECIAL_DEF("tan", 1, f_f, tan ),
    /* ES6 */
    JS_CFUNC_SPECIAL_DEF("trunc", 1, f_f, trunc ),
    JS_CFUNC_SPECIAL_DEF("sign", 1, f_f, js_math_sign ),
    JS_CFUNC_SPECIAL_DEF("cosh", 1, f_f, cosh ),
    JS_CFUNC_SPECIAL_DEF("sinh", 1, f_f, sinh ),
    JS_CFUNC_SPECIAL_DEF("tanh", 1, f_f, tanh ),
    JS_CFUNC_SPECIAL_DEF("acosh", 1, f_f, acosh ),
    JS_CFUNC_SPECIAL_DEF("asinh", 1, f_f, asinh ),
    JS_CFUNC_SPECIAL_DEF("atanh", 1, f_f, atanh ),
    JS_CFUNC_SPECIAL_DEF("expm1", 1, f_f, expm1 ),
    JS_CFUNC_SPECIAL_DEF("log1p", 1, f_f, log1p ),
    JS_CFUNC_SPECIAL_DEF("log2", 1, f_f, log2 ),
    JS_CFUNC_SPECIAL_DEF("log10", 1, f_f, log10 ),
    JS_CFUNC_SPECIAL_DEF("cbrt", 1, f_f, cbrt ),
    JS_CFUNC_DEF("hypot", 2, jsMathHypot ),
    JS_CFUNC_DEF("random", 0, jsMathRandom ),
    JS_CFUNC_SPECIAL_DEF("f16round", 1, f_f, js_math_f16round ),
    JS_CFUNC_SPECIAL_DEF("fround", 1, f_f, js_math_fround ),
    JS_CFUNC_DEF("imul", 2, jsMathImul ),
    JS_CFUNC_DEF("clz32", 1, jsMathClz32 ),
    JS_CFUNC_DEF("sumPrecise", 1, js_math_sumPrecise ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Math", JS_PROP_CONFIGURABLE ),
    JS_PROP_DOUBLE_DEF("E", 2.718281828459045, 0 ),
    JS_PROP_DOUBLE_DEF("LN10", 2.302585092994046, 0 ),
    JS_PROP_DOUBLE_DEF("LN2", 0.6931471805599453, 0 ),
    JS_PROP_DOUBLE_DEF("LOG2E", 1.4426950408889634, 0 ),
    JS_PROP_DOUBLE_DEF("LOG10E", 0.4342944819032518, 0 ),
    JS_PROP_DOUBLE_DEF("PI", 3.141592653589793, 0 ),
    JS_PROP_DOUBLE_DEF("SQRT1_2", 0.7071067811865476, 0 ),
    JS_PROP_DOUBLE_DEF("SQRT2", 1.4142135623730951, 0 ),
};

const JSCFunctionListEntry jsMathObject[] = {
    JS_OBJECT_DEF("Math", jsMathFunctions, countof(jsMathFunctions), JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE ),
};

/* Date */

/* OS dependent. d = argv[0] is in ms from 1970. Return the difference
   between UTC time and local time 'd' in minutes */
int getTimezoneOffset(int64_t time, JSPal *pal)
{
    return jspal_get_timezone_offset(pal, time);
}

#if 0
static JSValue js___date_getTimezoneOffset(JSContext *context, JSValueConst thisValue,
                                           int argumentCount, JSValueConst *argumentValues)
{
    double dd;

    if (context->ToFloat64(&dd, argumentValues[0]))
        return JS_EXCEPTION;
    if (isnan(dd))
        return __JS_NewFloat64(context, dd);
    else
        return context->NewInt32(getTimezoneOffset((int64_t)dd, context->runtime->pal));
}

static JSValue jsGetPrototypeFromConstructor(JSContext *context, JSValueConst constructor,
                                          JSValueConst definitionPrototype)
{
    JSValue prototype;
    prototype = context->GetProperty(constructor, JS_ATOM_prototype);
    if (JS_IsException(prototype))
        return prototype;
    if (!JS_IsObject(prototype)) {
        context->FreeValue(prototype);
        prototype = context->DupValue(definitionPrototype);
    }
    return prototype;
}

/* create a new date object */
JSValue jsDateCreate(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    JSValue object, prototype;
    prototype = jsGetPrototypeFromConstructor(context, argumentValues[0], argumentValues[1]);
    if (JS_IsException(prototype))
        return prototype;
    object = context->NewObjectProtoClass(prototype, JS_CLASS_DATE);
    context->FreeValue(prototype);
    if (!JS_IsException(object))
        JS_SetObjectData(context, object, context->DupValue(argumentValues[2]));
    return object;
}
#endif
