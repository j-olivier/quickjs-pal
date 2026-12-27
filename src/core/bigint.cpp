/*
 * QuickJS Javascript Engine
 *
 * bigint support
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

/* bigint support */

#define JS_BIGINT_MAX_SIZE ((1024 * 1024) / JS_LIMB_BITS) /* in limbs */

/* it is currently assumed that JS_SHORT_BIG_INT_BITS <= JS_LIMB_BITS */
#define JS_SHORT_BIG_INT_MIN INT32_MIN
#define JS_SHORT_BIG_INT_MAX INT32_MAX

#define ADDC(result, carryOut, op1, op2, carryIn)        \
do {                                                    \
    jsLimbT __v, __a, __k, __k1;                      \
    __v = (op1);                                        \
    __a = __v + (op2);                                  \
    __k1 = __a < __v;                                   \
    __k = (carryIn);                                   \
    __a = __a + __k;                                    \
    carryOut = (__a < __k) | __k1;                     \
    result = __a;                                          \
} while (0)

#if JS_LIMB_BITS == 32
/* a != 0 */
static inline jsLimbT jsLimbClz(jsLimbT a)
{
    return clz32(a);
}
#else
static inline jsLimbT jsLimbClz(jsLimbT a)
{
    return clz64(a);
}
#endif

/* handle a = 0 too */
static inline jsLimbT jsLimbSafeClz(jsLimbT a)
{
    if (a == 0)
        return JS_LIMB_BITS;
    else
        return jsLimbClz(a);
}

static jsLimbT mpAdd(jsLimbT *result, const jsLimbT *op1, const jsLimbT *op2,
                     jsLimbT n, jsLimbT carry)
{
    int i;
    for(i = 0;i < n; i++) {
        ADDC(result[i], carry, op1[i], op2[i], carry);
    }
    return carry;
}

static jsLimbT mpSubtract(jsLimbT *result, const jsLimbT *op1, const jsLimbT *op2,
                        int n, jsLimbT carry)
{
    int i;
    jsLimbT k, a, v, k1;

    k = carry;
    for(i=0;i<n;i++) {
        v = op1[i];
        a = v - op2[i];
        k1 = a > v;
        v = a - k;
        k = (v > a) | k1;
        result[i] = v;
    }
    return k;
}

/* compute 0 - op2. carry = 0 or 1. */
static jsLimbT mpNegative(jsLimbT *result, const jsLimbT *op2, int n)
{
    int i;
    jsLimbT v, carry;

    carry = 1;
    for(i=0;i<n;i++) {
        v = ~op2[i] + carry;
        carry = v < carry;
        result[i] = v;
    }
    return carry;
}

/* tabr[] = taba[] * b + l. Return the high carry */
static jsLimbT mpMul1(jsLimbT *tabr, const jsLimbT *taba, jsLimbT n,
                      jsLimbT b, jsLimbT l)
{
    jsLimbT i;
    jsDlimbT t;

    for(i = 0; i < n; i++) {
        t = (jsDlimbT)taba[i] * (jsDlimbT)b + l;
        tabr[i] = t;
        l = t >> JS_LIMB_BITS;
    }
    return l;
}

static jsLimbT mpDiv1(jsLimbT *tabr, const jsLimbT *taba, jsLimbT n,
                      jsLimbT b, jsLimbT r)
{
    jsSlimbT i;
    jsDlimbT a1;
    for(i = n - 1; i >= 0; i--) {
        a1 = ((jsDlimbT)r << JS_LIMB_BITS) | taba[i];
        tabr[i] = a1 / b;
        r = a1 % b;
    }
    return r;
}

/* tabr[] += taba[] * b, return the high word. */
static jsLimbT mpAddMul1(jsLimbT *tabr, const jsLimbT *taba, jsLimbT n,
                          jsLimbT b)
{
    jsLimbT i, l;
    jsDlimbT t;

    l = 0;
    for(i = 0; i < n; i++) {
        t = (jsDlimbT)taba[i] * (jsDlimbT)b + l + tabr[i];
        tabr[i] = t;
        l = t >> JS_LIMB_BITS;
    }
    return l;
}

/* size of the result : op1_size + op2_size. */
static void mpMultiplyBasecase(jsLimbT *result,
                            const jsLimbT *op1, jsLimbT op1Size,
                            const jsLimbT *op2, jsLimbT op2Size)
{
    int i;
    jsLimbT r;
    
    result[op1Size] = mpMul1(result, op1, op1Size, op2[0], 0);
    for(i=1;i<op2Size;i++) {
        r = mpAddMul1(result + i, op1, op1Size, op2[i]);
        result[i + op1Size] = r;
    }
}

/* tabr[] -= taba[] * b. Return the value to substract to the high
   word. */
static jsLimbT mpSubtractMul1(jsLimbT *tabr, const jsLimbT *taba, jsLimbT n,
                          jsLimbT b)
{
    jsLimbT i, l;
    jsDlimbT t;

    l = 0;
    for(i = 0; i < n; i++) {
        t = tabr[i] - (jsDlimbT)taba[i] * (jsDlimbT)b - l;
        tabr[i] = t;
        l = -(t >> JS_LIMB_BITS);
    }
    return l;
}

/* WARNING: d must be >= 2^(JS_LIMB_BITS-1) */
static inline jsLimbT udiv1normInitialize(jsLimbT d)
{
    jsLimbT a0, a1;
    a1 = -d - 1;
    a0 = -1;
    return (((jsDlimbT)a1 << JS_LIMB_BITS) | a0) / d;
}

/* return the quotient and the remainder in '*pr'of 'a1*2^JS_LIMB_BITS+a0
   / d' with 0 <= a1 < d. */
static inline jsLimbT udiv1norm(jsLimbT *propertySlot, jsLimbT a1, jsLimbT a0,
                                jsLimbT d, jsLimbT directInv)
{
    jsLimbT n1m, nAdj, q, r, ah;
    jsDlimbT a;
    n1m = ((jsSlimbT)a0 >> (JS_LIMB_BITS - 1));
    nAdj = a0 + (n1m & d);
    a = (jsDlimbT)directInv * (a1 - n1m) + nAdj;
    q = (a >> JS_LIMB_BITS) + a1;
    /* compute a - q * r and update q so that the remainder is\
       between 0 and d - 1 */
    a = ((jsDlimbT)a1 << JS_LIMB_BITS) | a0;
    a = a - (jsDlimbT)q * d - d;
    ah = a >> JS_LIMB_BITS;
    q += 1 + ah;
    r = (jsLimbT)a + (ah & d);
    *propertySlot = r;
    return q;
}

#define UDIV1NORM_THRESHOLD 3

/* b must be >= 1 << (JS_LIMB_BITS - 1) */
static jsLimbT mpDiv1norm(jsLimbT *tabr, const jsLimbT *taba, jsLimbT n,
                          jsLimbT b, jsLimbT r)
{
    jsSlimbT i;

    if (n >= UDIV1NORM_THRESHOLD) {
        jsLimbT bInv;
        bInv = udiv1normInitialize(b);
        for(i = n - 1; i >= 0; i--) {
            tabr[i] = udiv1norm(&r, r, taba[i], b, bInv);
        }
    } else {
        jsDlimbT a1;
        for(i = n - 1; i >= 0; i--) {
            a1 = ((jsDlimbT)r << JS_LIMB_BITS) | taba[i];
            tabr[i] = a1 / b;
            r = a1 % b;
        }
    }
    return r;
}

/* base case division: divides taba[0..na-1] by tabb[0..nb-1]. tabb[nb
   - 1] must be >= 1 << (JS_LIMB_BITS - 1). na - nb must be >= 0. 'taba'
   is modified and contains the remainder (nb limbs). tabq[0..na-nb]
   contains the quotient with tabq[na - nb] <= 1. */
static void mpDivnorm(jsLimbT *tabq, jsLimbT *taba, jsLimbT na,
                       const jsLimbT *tabb, jsLimbT nb)
{
    jsLimbT r, a, c, q, v, b1, b1Inv, n, dummyR;
    int i, j;

    b1 = tabb[nb - 1];
    if (nb == 1) {
        taba[0] = mpDiv1norm(tabq, taba, na, b1, 0);
        return;
    }
    n = na - nb;

    if (n >= UDIV1NORM_THRESHOLD)
        b1Inv = udiv1normInitialize(b1);
    else
        b1Inv = 0;

    /* first iteration: the quotient is only 0 or 1 */
    q = 1;
    for(j = nb - 1; j >= 0; j--) {
        if (taba[n + j] != tabb[j]) {
            if (taba[n + j] < tabb[j])
                q = 0;
            break;
        }
    }
    tabq[n] = q;
    if (q) {
        mpSubtract(taba + n, taba + n, tabb, nb, 0);
    }

    for(i = n - 1; i >= 0; i--) {
        if (unlikely(taba[i + nb] >= b1)) {
            q = -1;
        } else if (b1Inv) {
            q = udiv1norm(&dummyR, taba[i + nb], taba[i + nb - 1], b1, b1Inv);
        } else {
            jsDlimbT al;
            al = ((jsDlimbT)taba[i + nb] << JS_LIMB_BITS) | taba[i + nb - 1];
            q = al / b1;
            r = al % b1;
        }
        r = mpSubtractMul1(taba + i, tabb, nb, q);

        v = taba[i + nb];
        a = v - r;
        c = (a > v);
        taba[i + nb] = a;

        if (c != 0) {
            /* negative result */
            for(;;) {
                q--;
                c = mpAdd(taba + i, taba + i, tabb, nb, 0);
                /* propagate carry and test if positive result */
                if (c != 0) {
                    if (++taba[i + nb] == 0) {
                        break;
                    }
                }
            }
        }
        tabq[i] = q;
    }
}

/* 1 <= shift <= JS_LIMB_BITS - 1 */
static jsLimbT mpShl(jsLimbT *tabr, const jsLimbT *taba, int n,
                        int shift)
{
    int i;
    jsLimbT l, v;
    l = 0;
    for(i = 0; i < n; i++) {
        v = taba[i];
        tabr[i] = (v << shift) | l;
        l = v >> (JS_LIMB_BITS - shift);
    }
    return l;
}

/* r = (a + high*B^n) >> shift. Return the remainder r (0 <= r < 2^shift). 
   1 <= shift <= LIMB_BITS - 1 */
static jsLimbT mpShr(jsLimbT *tableR, const jsLimbT *tab, int n,
                        int shift, jsLimbT high)
{
    int i;
    jsLimbT l, a;

    l = high;
    for(i = n - 1; i >= 0; i--) {
        a = tab[i];
        tableR[i] = (a >> shift) | (l << (JS_LIMB_BITS - shift));
        l = a;
    }
    return l & (((jsLimbT)1 << shift) - 1);
}

JSBigInt *jsBigintNew(JSContext *context, int length)
{
    JSBigInt *r;
    if (length > JS_BIGINT_MAX_SIZE) {
        context->ThrowRangeError("BigInt is too large to allocate");
        return NULL;
    }
    r = (JSBigInt *)context->Malloc(sizeof(JSBigInt) + length * sizeof(jsLimbT));
    if (!r)
        return NULL;
    jsRegisterCode(r)->ref_count = 1;
    r->length = length;
    return r;
}

static JSBigInt *jsBigintSetSi(JSBigIntBuf *buffer, jsSlimbT a)
{
    JSBigInt *r = (JSBigInt *)buffer->bigIntBuffer;
    r->length = 1;
    r->tab[0] = a;
    return r;
}

static JSBigInt *jsBigintSetSi64(JSBigIntBuf *buffer, int64_t a)
{
#if JS_LIMB_BITS == 64
    return jsBigintSetSi(buffer, a);
#else
    JSBigInt *r = (JSBigInt *)buffer->bigIntBuffer;
    if (a >= INT32_MIN && a <= INT32_MAX) {
        r->length = 1;
        r->tab[0] = a;
    } else {
        r->length = 2;
        r->tab[0] = a;
        r->tab[1] = a >> JS_LIMB_BITS;
    }
    return r;
#endif
}

/* val must be a short big int */
JSBigInt *jsBigintSetShort(JSBigIntBuf *buffer, JSValueConst value)
{
    return jsBigintSetSi(buffer, value.asShortBigInt());
}

static JSBigInt *jsBigintNewSi(JSContext *context, jsSlimbT a)
{
    JSBigInt *r;
    r = jsBigintNew(context, 1);
    if (!r)
        return NULL;
    r->tab[0] = a;
    return r;
}

static JSBigInt *jsBigintNewSi64(JSContext *context, int64_t a)
{
#if JS_LIMB_BITS == 64
    return jsBigintNewSi(context, a);
#else
    if (a >= INT32_MIN && a <= INT32_MAX) {
        return jsBigintNewSi(context, a);
    } else {
        JSBigInt *r;
        r = jsBigintNew(context, 2);
        if (!r)
            return NULL;
        r->tab[0] = a;
        r->tab[1] = a >> 32;
        return r;
    }
#endif
}

static JSBigInt *jsBigintNewUi64(JSContext *context, uint64_t a)
{
    if (a <= INT64_MAX) {
        return jsBigintNewSi64(context, a);
    } else {
        JSBigInt *r;
        r = jsBigintNew(context, (65 + JS_LIMB_BITS - 1) / JS_LIMB_BITS);
        if (!r)
            return NULL;
#if JS_LIMB_BITS == 64
        r->tab[0] = a;
        r->tab[1] = 0;
#else
        r->tab[0] = a;
        r->tab[1] = a >> 32;
        r->tab[2] = 0;
#endif
        return r;
    }
}

static JSBigInt *jsBigintNewDi(JSContext *context, jsSdlimbT a)
{
    JSBigInt *r;
    if (a == (jsSlimbT)a) {
        r = jsBigintNew(context, 1);
        if (!r)
            return NULL;
        r->tab[0] = a;
    } else {
        r = jsBigintNew(context, 2);
        if (!r)
            return NULL;
        r->tab[0] = a;
        r->tab[1] = a >> JS_LIMB_BITS;
    }
    return r;
}

/* Remove redundant high order limbs. Warning: 'a' may be
   reallocated. Can never fail.
*/
static JSBigInt *jsBigintNormalize1(JSContext *context, JSBigInt *a, int l)
{
    jsLimbT v;

    assert(jsRegisterCode(a)->ref_count == 1);
    while (l > 1) {
        v = a->tab[l - 1];
        if ((v != 0 && v != -1) ||
            (v & 1) != (a->tab[l - 2] >> (JS_LIMB_BITS - 1))) {
            break;
        }
        l--;
    }
    if (l != a->length) {
        JSBigInt *a1;
        /* realloc to reduce the size */
        a->length = l;
        a1 = (JSBigInt *)context->Realloc(a, jsFlexSize(sizeof(JSBigInt), l, sizeof(jsLimbT)));
        if (a1)
            a = a1;
    }
    return a;
}

JSBigInt *jsBigintNormalize(JSContext *context, JSBigInt *a)
{
    return jsBigintNormalize1(context, a, a->length);
}


static jsSlimbT jsBigintGetSiSat(const JSBigInt *a)
{
    if (a->length == 1) {
        return a->tab[0];
    } else {
#if JS_LIMB_BITS == 32
        if (jsBigintSign(a))
            return INT32_MIN;
        else
            return INT32_MAX;
#else
        if (jsBigintSign(a))
            return INT64_MIN;
        else
            return INT64_MAX;
#endif
    }
}

/* add the op1 limb */
JSBigInt *jsBigintExtend(JSContext *context, JSBigInt *r,
                                  jsLimbT op1)
{
    int n2 = r->length;
    if ((op1 != 0 && op1 != -1) ||
        (op1 & 1) != r->tab[n2 - 1] >> (JS_LIMB_BITS - 1)) {
        JSBigInt *r1;
        r1 = (JSBigInt *)context->Realloc(r,
                        jsFlexSize(sizeof(JSBigInt), n2 + 1, sizeof(jsLimbT)));
        if (!r1) {
            context->Free(r);
            return NULL;
        }
        r = r1;
        r->length = n2 + 1;
        r->tab[n2] = op1;
    } else {
        /* otherwise still need to normalize the result */
        r = jsBigintNormalize(context, r);
    }
    return r;
}

/* return NULL in case of error. Compute a + b (b_neg = 0) or a - b
   (b_neg = 1) */
/* XXX: optimize */
static JSBigInt *jsBigintAdd(JSContext *context, const JSBigInt *a,
                               const JSBigInt *b, int bNegative)
{
    JSBigInt *r;
    int n1, n2, i;
    jsLimbT carry, op1, op2, aSign, bSign;
    
    n2 = maximumInt(a->length, b->length);
    n1 = minimumInt(a->length, b->length);
    r = jsBigintNew(context, n2);
    if (!r)
        return NULL;
    /* XXX: optimize */
    /* common part */
    carry = bNegative;
    for(i = 0; i < n1; i++) {
        op1 = a->tab[i];
        op2 = b->tab[i] ^ (-bNegative);
        ADDC(r->tab[i], carry, op1, op2, carry);
    }
    aSign = -jsBigintSign(a);
    bSign = (-jsBigintSign(b)) ^ (-bNegative);
    /* part with sign extension of one operand  */
    if (a->length > b->length) {
        for(i = n1; i < n2; i++) {
            op1 = a->tab[i];
            ADDC(r->tab[i], carry, op1, bSign, carry);
        }
    } else if (a->length < b->length) {
        for(i = n1; i < n2; i++) {
            op2 = b->tab[i] ^ (-bNegative);
            ADDC(r->tab[i], carry, aSign, op2, carry);
        }
    }

    /* part with sign extension for both operands. Extend the result
       if necessary */
    return jsBigintExtend(context, r, aSign + bSign + carry);
}

/* XXX: optimize */
static JSBigInt *jsBigintNegative(JSContext *context, const JSBigInt *a)
{
    JSBigIntBuf buffer;
    JSBigInt *b;
    b = jsBigintSetSi(&buffer, 0);
    return jsBigintAdd(context, b, a, 1);
}

static JSBigInt *jsBigintMultiply(JSContext *context, const JSBigInt *a,
                               const JSBigInt *b)
{
    JSBigInt *r;
    
    r = jsBigintNew(context, a->length + b->length);
    if (!r)
        return NULL;
    mpMultiplyBasecase(r->tab, a->tab, a->length, b->tab, b->length);
    /* correct the result if negative operands (no overflow is
       possible) */
    if (jsBigintSign(a))
        mpSubtract(r->tab + a->length, r->tab + a->length, b->tab, b->length, 0);
    if (jsBigintSign(b))
        mpSubtract(r->tab + b->length, r->tab + b->length, a->tab, a->length, 0);
    return jsBigintNormalize(context, r);
}

/* return the division or the remainder. 'b' must be != 0. return NULL
   in case of exception (division by zero or memory error) */
static JSBigInt *jsBigintDivrem(JSContext *context, const JSBigInt *a,
                                  const JSBigInt *b, BOOL isRemainder)
{
    JSBigInt *r, *q;
    jsLimbT *tabb, h;
    int na, nb, aSign, bSign, shift;
    
    if (b->length == 1 && b->tab[0] == 0) {
        context->ThrowRangeError("BigInt division by zero");
        return NULL;
    }
    
    aSign = jsBigintSign(a);
    bSign = jsBigintSign(b);
    na = a->length;
    nb = b->length;

    r = jsBigintNew(context, na + 2); 
    if (!r)
        return NULL;
    if (aSign) {
        mpNegative(r->tab, a->tab, na);
    } else {
        memcpy(r->tab, a->tab, na * sizeof(a->tab[0]));
    }
    /* normalize */
    while (na > 1 && r->tab[na - 1] == 0)
        na--;

    tabb = (jsLimbT *)context->Malloc(jsArraySize(nb, sizeof(tabb[0])));
    if (!tabb) {
        context->Free(r);
        return NULL;
    }
    if (bSign) {
        mpNegative(tabb, b->tab, nb);
    } else {
        memcpy(tabb, b->tab, nb * sizeof(tabb[0]));
    }
    /* normalize */
    while (nb > 1 && tabb[nb - 1] == 0)
        nb--;

    /* trivial case if 'a' is small */
    if (na < nb) {
        context->Free(r);
        context->Free(tabb);
        if (isRemainder) {
            /* r = a */
            r = jsBigintNew(context, a->length);
            if (!r)
                return NULL;
            memcpy(r->tab, a->tab, a->length * sizeof(a->tab[0])); 
            return r;
        } else {
            /* q = 0 */
            return jsBigintNewSi(context, 0);
        }
    }

    /* normalize 'b' */
    shift = jsLimbClz(tabb[nb - 1]);
    if (shift != 0) {
        mpShl(tabb, tabb, nb, shift);
        h = mpShl(r->tab, r->tab, na, shift);
        if (h != 0)
            r->tab[na++] = h;
    }

    q = jsBigintNew(context, na - nb + 2); /* one more limb for the sign */
    if (!q) {
        context->Free(r);
        context->Free(tabb);
        return NULL;
    }

    //    js_bigint_dump1(ctx, "a", r->tab, na);
    //    js_bigint_dump1(ctx, "b", tabb, nb);
    mpDivnorm(q->tab, r->tab, na, tabb, nb);
    context->Free(tabb);

    if (isRemainder) {
        context->Free(q);
        if (shift != 0)
            mpShr(r->tab, r->tab, nb, shift, 0);
        r->tab[nb++] = 0;
        if (aSign)
            mpNegative(r->tab, r->tab, nb);
        r = jsBigintNormalize1(context, r, nb);
        return r;
    } else {
        context->Free(r);
        q->tab[na - nb + 1] = 0;
        if (aSign ^ bSign) {
            mpNegative(q->tab, q->tab, q->length);
        }
        q = jsBigintNormalize(context, q);
        return q;
    }
}

/* and, or, xor */
static JSBigInt *jsBigintLogic(JSContext *context, const JSBigInt *a,
                                 const JSBigInt *b, OPCodeEnum op)
{
    JSBigInt *r;
    jsLimbT bSign;
    int a_len, bLength, i;

    if (a->length < b->length) {
        const JSBigInt *temporary;
        temporary = a;
        a = b;
        b = temporary;
    }
    /* a_len >= b_len */
    a_len = a->length;
    bLength = b->length;
    bSign = -jsBigintSign(b);

    r = jsBigintNew(context, a_len);
    if (!r)
        return NULL;
    switch(op) {
    case OP_or:
        for(i = 0; i < bLength; i++) {
            r->tab[i] = a->tab[i] | b->tab[i];
        }
        for(i = bLength; i < a_len; i++) {
            r->tab[i] = a->tab[i] | bSign;
        }
        break;
    case OP_and:
        for(i = 0; i < bLength; i++) {
            r->tab[i] = a->tab[i] & b->tab[i];
        }
        for(i = bLength; i < a_len; i++) {
            r->tab[i] = a->tab[i] & bSign;
        }
        break;
    case OP_xor:
        for(i = 0; i < bLength; i++) {
            r->tab[i] = a->tab[i] ^ b->tab[i];
        }
        for(i = bLength; i < a_len; i++) {
            r->tab[i] = a->tab[i] ^ bSign;
        }
        break;
    default:
        context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_bigint_logic: unhandled op");
        return NULL;
    }
    return jsBigintNormalize(context, r);
}

static JSBigInt *jsBigintNot(JSContext *context, const JSBigInt *a)
{
    JSBigInt *r;
    int i;
    
    r = jsBigintNew(context, a->length);
    if (!r)
        return NULL;
    for(i = 0; i < a->length; i++) {
        r->tab[i] = ~a->tab[i];
    }
    /* no normalization is needed */
    return r;
}

static JSBigInt *jsBigintShl(JSContext *context, const JSBigInt *a,
                               unsigned int shift1)
{
    int d, i, shift;
    JSBigInt *r;
    jsLimbT l;

    if (a->length == 1 && a->tab[0] == 0)
        return jsBigintNewSi(context, 0); /* zero case */
    d = shift1 / JS_LIMB_BITS;
    shift = shift1 % JS_LIMB_BITS;
    r = jsBigintNew(context, a->length + d);
    if (!r)
        return NULL;
    for(i = 0; i < d; i++)
        r->tab[i] = 0;
    if (shift == 0) {
        for(i = 0; i < a->length; i++) {
            r->tab[i + d] = a->tab[i];
        }
    } else {
        l = mpShl(r->tab + d, a->tab, a->length, shift);
        if (jsBigintSign(a))
            l |= (jsLimbT)(-1) << shift;
        r = jsBigintExtend(context, r, l);
    }
    return r;
}

static JSBigInt *jsBigintShr(JSContext *context, const JSBigInt *a,
                               unsigned int shift1)
{
    int d, i, shift, aSign, n1;
    JSBigInt *r;

    d = shift1 / JS_LIMB_BITS;
    shift = shift1 % JS_LIMB_BITS;
    aSign = jsBigintSign(a);
    if (d >= a->length)
        return jsBigintNewSi(context, -aSign);
    n1 = a->length - d;
    r = jsBigintNew(context, n1);
    if (!r)
        return NULL;
    if (shift == 0) {
        for(i = 0; i < n1; i++) {
            r->tab[i] = a->tab[i + d];
        }
        /* no normalization is needed */
    } else {
        mpShr(r->tab, a->tab + d, n1, shift, -aSign);
        r = jsBigintNormalize(context, r);
    }
    return r;
}

static JSBigInt *jsBigintPower(JSContext *context, const JSBigInt *a, JSBigInt *b)
{
    uint32_t e;
    int n_bits, i;
    JSBigInt *r, *r1;
    
    /* b must be >= 0 */
    if (jsBigintSign(b)) {
        context->ThrowRangeError("BigInt negative exponent");
        return NULL;
    }
    if (b->length == 1 && b->tab[0] == 0) {
        /* a^0 = 1 */
        return jsBigintNewSi(context, 1);
    } else if (a->length == 1) {
        jsLimbT v;
        BOOL is_neg;

        v = a->tab[0];
        if (v <= 1)
            return jsBigintNewSi(context, v);
        else if (v == -1)
            return jsBigintNewSi(context, 1 - 2 * (b->tab[0] & 1));
        is_neg = (jsSlimbT)v < 0;
        if (is_neg)
            v = -v;
        if ((v & (v - 1)) == 0) {
            uint64_t e1;
            int n;
            /* v = 2^n */
            n = JS_LIMB_BITS - 1 - jsLimbClz(v);
            if (b->length > 1)
                goto overflow;
            if (b->tab[0] > INT32_MAX)
                goto overflow;
            e = b->tab[0];
            e1 = (uint64_t)e * n;
            if (e1 > JS_BIGINT_MAX_SIZE * JS_LIMB_BITS)
                goto overflow;
            e = e1;
            if (is_neg)
                is_neg = b->tab[0] & 1;
            r = jsBigintNew(context,
                              (e + JS_LIMB_BITS + 1 - is_neg) / JS_LIMB_BITS);
            if (!r)
                return NULL;
            memset(r->tab, 0, sizeof(r->tab[0]) * r->length);
            r->tab[e / JS_LIMB_BITS] =
                (jsLimbT)(1 - 2 * is_neg) << (e % JS_LIMB_BITS);
            return r;
        }
    }
    if (b->length > 1)
        goto overflow;
    if (b->tab[0] > INT32_MAX)
        goto overflow;
    e = b->tab[0];
    n_bits = 32 - clz32(e);

    r = jsBigintNew(context, a->length);
    if (!r)
        return NULL;
    memcpy(r->tab, a->tab, a->length * sizeof(a->tab[0]));
    for(i = n_bits - 2; i >= 0; i--) {
        r1 = jsBigintMultiply(context, r, r);
        if (!r1)
            return NULL;
        context->Free(r);
        r = r1;
        if ((e >> i) & 1) {
            r1 = jsBigintMultiply(context, r, a);
            if (!r1)
                return NULL;
            context->Free(r);
            r = r1;
        }
    }
    return r;
 overflow:
    context->ThrowRangeError("BigInt is too large");
    return NULL;
}

/* return (mant, exp) so that abs(a) ~ mant*2^(exp - (limb_bits -
   1). a must be != 0. */
static uint64_t jsBigintGetMantExp(JSContext *context,
                                       int *pexp, const JSBigInt *a)
{
    jsLimbT t[4 - JS_LIMB_BITS / 32], carry, v, lowBits;
    int n1, n2, sgn, shift, i, j, e;
    uint64_t a1, a0;

    n2 = 4 - JS_LIMB_BITS / 32;
    n1 = a->length - n2;
    sgn = jsBigintSign(a);

    /* low_bits != 0 if there are a non zero low bit in abs(a) */
    lowBits = 0;
    carry = sgn;
    for(i = 0; i < n1; i++) {
        v = (a->tab[i] ^ (-sgn)) + carry;
        carry = v < carry;
        lowBits |= v;
    }
    /* get the n2 high limbs of abs(a) */
    for(j = 0; j < n2; j++) {
        i = j + n1;
        if (i < 0) {
            v = 0;
        } else {
            v = (a->tab[i] ^ (-sgn)) + carry;
            carry = v < carry;
        }
        t[j] = v;
    }
    
#if JS_LIMB_BITS == 32
    a1 = ((uint64_t)t[2] << 32) | t[1];
    a0 = (uint64_t)t[0] << 32;
#else
    a1 = t[1];
    a0 = t[0];
#endif
    a0 |= (lowBits != 0);
    /* normalize */
    if (a1 == 0) {
        /* JS_LIMB_BITS = 64 bit only */
        shift = 64;
        a1 = a0;
        a0 = 0;
    } else {
        shift = clz64(a1);
        if (shift != 0) {
            a1 = (a1 << shift) | (a0 >> (64 - shift));
            a0 <<= shift;
        }
    }
    a1 |= (a0 != 0); /* keep the bits for the final rounding */
    /* compute the exponent */
    e = a->length * JS_LIMB_BITS - shift - 1;
    *pexp = e;
    return a1;
}

/* shift left with round to nearest, ties to even. n >= 1 */
static uint64_t shrRndn(uint64_t a, int n)
{
    uint64_t addend = ((a >> n) & 1) + ((1 << (n - 1)) - 1);
    return (a + addend) >> n;
}

/* convert to float64 with round to nearest, ties to even. Return
   +/-infinity if too large. */
double jsBigintToFloat64(JSContext *context, const JSBigInt *a)
{
    int sgn, e;
    uint64_t mant;

    if (a->length == 1) {
        /* fast case, including zero */
        return (double)(jsSlimbT)a->tab[0];
    }

    sgn = jsBigintSign(a);
    mant = jsBigintGetMantExp(context, &e, a);
    if (e > 1023) {
        /* overflow: return infinity */
        mant = 0;
        e = 1024;
    } else {
        mant = (mant >> 1) | (mant & 1); /* avoid overflow in rounding */
        mant = shrRndn(mant, 10);
        /* rounding can cause an overflow */
        if (mant >= ((uint64_t)1 << 53)) {
            mant >>= 1;
            e++;
        }
        mant &= (((uint64_t)1 << 52) - 1);
    }
    return uint64AsFloat64(((uint64_t)sgn << 63) |
                             ((uint64_t)(e + 1023) << 52) |
                             mant);
}

/* return (1, NULL) if not an integer, (2, NULL) if NaN or Infinity,
   (0, n) if an integer, (0, NULL) in case of memory error */
JSBigInt *jsBigintFromFloat64(JSContext *context, int *pres, double a1)
{
    uint64_t a = float64AsUint64(a1);
    int sgn, e, shift;
    uint64_t mant;
    JSBigIntBuf buffer;
    JSBigInt *r;
    
    sgn = a >> 63;
    e = (a >> 52) & ((1 << 11) - 1);
    mant = a & (((uint64_t)1 << 52) - 1);
    if (e == 2047) {
        /* NaN, Infinity */
        *pres = 2;
        return NULL;
    }
    if (e == 0 && mant == 0) {
        /* zero */
        *pres = 0;
        return jsBigintNewSi(context, 0);
    }
    e -= 1023;
    /* 0 < a < 1 : not an integer */
    if (e < 0)
        goto notAnInteger;
    mant |= (uint64_t)1 << 52;
    if (e < 52) {
        shift = 52 - e;
        /* check that there is no fractional part */
        if (mant & (((uint64_t)1 << shift) - 1)) {
        notAnInteger:
            *pres = 1;
            return NULL;
        }
        mant >>= shift;
        e = 0;
    } else {
        e -= 52;
    }
    if (sgn)
        mant = -mant;
    /* the integer is mant*2^e */
    r = jsBigintSetSi64(&buffer, (int64_t)mant);
    *pres = 0;
    return jsBigintShl(context, r, e);
}

/* return -1, 0, 1 or (2) (unordered) */
static int jsBigintFloat64Compare(JSContext *context, const JSBigInt *a,
                                 double b)
{
    int bSign, aSign, e, f;
    uint64_t mant, b1, aMant;
    
    b1 = float64AsUint64(b);
    bSign = b1 >> 63;
    e = (b1 >> 52) & ((1 << 11) - 1);
    mant = b1 & (((uint64_t)1 << 52) - 1);
    aSign = jsBigintSign(a);
    if (e == 2047) {
        if (mant != 0) {
            /* NaN */
            return 2;
        } else {
            /* +/- infinity */
            return 2 * bSign - 1;
        }
    } else if (e == 0 && mant == 0) {
        /* b = +/-0 */
        if (a->length == 1 && a->tab[0] == 0)
            return 0;
        else
            return 1 - 2 * aSign;
    } else if (a->length == 1 && a->tab[0] == 0) {
        /* a = 0, b != 0 */
        return 2 * bSign - 1;
    } else if (aSign != bSign) {
        return 1 - 2 * aSign;
    } else {
        e -= 1023;
        /* Note: handling denormals is not necessary because we
           compare to integers hence f >= 0 */
        /* compute f so that 2^f <= abs(a) < 2^(f+1) */
        aMant = jsBigintGetMantExp(context, &f, a);
        if (f != e) {
            if (f < e)
                return 2 * aSign - 1;
            else
                return 1 - 2 * aSign;
        } else {
            mant = (mant | ((uint64_t)1 << 52)) << 11; /* align to a_mant */
            if (aMant < mant)
                return 2 * aSign - 1;
            else if (aMant > mant)
                return 1 - 2 * aSign;
            else
                return 0;
        }
    }
}

/* return -1, 0 or 1 */
static int jsBigintCompare(JSContext *context, const JSBigInt *a,
                         const JSBigInt *b)
{
    int aSign, bSign, result, i;
    aSign = jsBigintSign(a);
    bSign = jsBigintSign(b);
    if (aSign != bSign) {
        result = 1 - 2 * aSign;
    } else {
        /* we assume the numbers are normalized */
        if (a->length != b->length) {
            if (a->length < b->length)
                result = 2 * aSign - 1;
            else
                result = 1 - 2 * aSign;
        } else {
            result = 0;
            for(i = a->length -1; i >= 0; i--) {
                if (a->tab[i] != b->tab[i]) {
                    if (a->tab[i] < b->tab[i])
                        result = -1;
                    else
                        result = 1;
                    break;
                }
            }
        }
    }
    return result;
}

/* contains 10^i */
static const jsLimbT jsPowerDec[JS_LIMB_DIGITS + 1] = {
    1U,
    10U,
    100U,
    1000U,
    10000U,
    100000U,
    1000000U,
    10000000U,
    100000000U,
    1000000000U,
#if JS_LIMB_BITS == 64
    10000000000U,
    100000000000U,
    1000000000000U,
    10000000000000U,
    100000000000000U,
    1000000000000000U,
    10000000000000000U,
    100000000000000000U,
    1000000000000000000U,
    10000000000000000000U,
#endif
};

/* syntax: [-]digits in base radix. Return NULL if memory error. radix
   = 10, 2, 8 or 16. */
static JSBigInt *jsBigintFromString(JSContext *context,
                                       const char *str, int radix)
{
    const char *p = str;
    size_t nDigits1;
    int is_neg, nDigits, nLimbs, length, log2Radix, n_bits, i;
    JSBigInt *r;
    jsLimbT v, c, h;
    
    is_neg = 0;
    if (*p == '-') {
        is_neg = 1;
        p++;
    }
    while (*p == '0')
        p++;
    nDigits1 = strlen(p);
    /* the real check for overflox is done js_bigint_new(). Here
       we just avoid integer overflow */
    if (nDigits1 > JS_BIGINT_MAX_SIZE * JS_LIMB_BITS) {
        context->ThrowRangeError("BigInt is too large to allocate");
        return NULL;
    }
    nDigits = nDigits1;
    log2Radix = 32 - clz32(radix - 1); /* ceil(log2(radix)) */
    /* compute the maximum number of limbs */
    if (radix == 10) {
        n_bits = (nDigits * 27 + 7) / 8; /* >= ceil(n_digits * log2(10)) */
    } else {
        n_bits = nDigits * log2Radix;
    }
    /* we add one extra bit for the sign */
    nLimbs = maximumInt(1, n_bits / JS_LIMB_BITS + 1);
    r = jsBigintNew(context, nLimbs);
    if (!r)
        return NULL;
    if (radix == 10) {
        int digitsPerLimb = JS_LIMB_DIGITS;
        length = 1;
        r->tab[0] = 0;
        for(;;) {
            /* XXX: slow */
            v = 0;
            for(i = 0; i < digitsPerLimb; i++) {
                c = toDigit(*p);
                if (c >= radix)
                    break;
                p++;
                v = v * 10 + c;
            }
            if (i == 0)
                break;
            if (length == 1 && r->tab[0] == 0) {
                r->tab[0] = v;
            } else {
                h = mpMul1(r->tab, r->tab, length, jsPowerDec[i], v);
                if (h != 0) {
                    r->tab[length++] = h;
                }
            }
        }
        /* add one extra limb to have the correct sign*/
        if ((r->tab[length - 1] >> (JS_LIMB_BITS - 1)) != 0)
            r->tab[length++] = 0;
        r->length = length;
    } else {
        unsigned int bitPosition, shift, position;
        
        /* power of two base: no multiplication is needed */
        r->length = nLimbs;
        memset(r->tab, 0, sizeof(r->tab[0]) * nLimbs);
        for(i = 0; i < nDigits; i++) {
            c = toDigit(p[nDigits - 1 - i]);
            assert(c < radix);
            bitPosition = i * log2Radix;
            shift = bitPosition & (JS_LIMB_BITS - 1);
            position = bitPosition / JS_LIMB_BITS;
            r->tab[position] |= c << shift;
            /* if log2_radix does not divide JS_LIMB_BITS, needed an
               additional op */
            if (shift + log2Radix > JS_LIMB_BITS) {
                r->tab[position + 1] |= c >> (JS_LIMB_BITS - shift);
            }
        }
    }
    r = jsBigintNormalize(context, r);
    /* XXX: could do it in place */
    if (is_neg) {
        JSBigInt *r1;
        r1 = jsBigintNegative(context, r);
        context->Free(r);
        r = r1;
    }
    return r;
}

/* 2 <= base <= 36 */
static char const digits[36] = {
  '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a', 'b',
  'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm', 'n',
  'o', 'p', 'q', 'r', 's', 't', 'u', 'v', 'w', 'x', 'y', 'z'
};

/* special version going backwards */
/* XXX: use dtoa.c */
static char *jsU64toa(char *q, int64_t n, unsigned int base)
{
    int digit;
    if (base == 10) {
        /* division by known base uses multiplication */
        do {
            digit = (uint64_t)n % 10;
            n = (uint64_t)n / 10;
            *--q = '0' + digit;
        } while (n != 0);
    } else {
        do {
            digit = (uint64_t)n % base;
            n = (uint64_t)n / base;
            *--q = digits[digit];
        } while (n != 0);
    }
    return q;
}

/* len >= 1. 2 <= radix <= 36 */
static char *limbToA(char *q, jsLimbT n, unsigned int radix, int length)
{
    int digit, i;

    if (radix == 10) {
        /* specific case with constant divisor */
        /* XXX: optimize */
        for(i = 0; i < length; i++) {
            digit = (jsLimbT)n % 10;
            n = (jsLimbT)n / 10;
            *--q = digit + '0';
        }
    } else {
        for(i = 0; i < length; i++) {
            digit = (jsLimbT)n % radix;
            n = (jsLimbT)n / radix;
            *--q = digits[digit];
        }
    }
    return q;
}

#define JS_RADIX_MAX 36

static const uint8_t digitsPerLimbTable[JS_RADIX_MAX - 1] = {
#if JS_LIMB_BITS == 32
32,20,16,13,12,11,10,10, 9, 9, 8, 8, 8, 8, 8, 7, 7, 7, 7, 7, 7, 7, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
#else
64,40,32,27,24,22,21,20,19,18,17,17,16,16,16,15,15,15,14,14,14,14,13,13,13,13,13,13,13,12,12,12,12,12,12,
#endif
};

static const jsLimbT radixBaseTable[JS_RADIX_MAX - 1] = {
#if JS_LIMB_BITS == 32
 0x00000000, 0xcfd41b91, 0x00000000, 0x48c27395,
 0x81bf1000, 0x75db9c97, 0x40000000, 0xcfd41b91,
 0x3b9aca00, 0x8c8b6d2b, 0x19a10000, 0x309f1021,
 0x57f6c100, 0x98c29b81, 0x00000000, 0x18754571,
 0x247dbc80, 0x3547667b, 0x4c4b4000, 0x6b5a6e1d,
 0x94ace180, 0xcaf18367, 0x0b640000, 0x0e8d4a51,
 0x1269ae40, 0x17179149, 0x1cb91000, 0x23744899,
 0x2b73a840, 0x34e63b41, 0x40000000, 0x4cfa3cc1,
 0x5c13d840, 0x6d91b519, 0x81bf1000,
#else
 0x0000000000000000, 0xa8b8b452291fe821, 0x0000000000000000, 0x6765c793fa10079d,
 0x41c21cb8e1000000, 0x3642798750226111, 0x8000000000000000, 0xa8b8b452291fe821,
 0x8ac7230489e80000, 0x4d28cb56c33fa539, 0x1eca170c00000000, 0x780c7372621bd74d,
 0x1e39a5057d810000, 0x5b27ac993df97701, 0x0000000000000000, 0x27b95e997e21d9f1,
 0x5da0e1e53c5c8000, 0xd2ae3299c1c4aedb, 0x16bcc41e90000000, 0x2d04b7fdd9c0ef49,
 0x5658597bcaa24000, 0xa0e2073737609371, 0x0c29e98000000000, 0x14adf4b7320334b9,
 0x226ed36478bfa000, 0x383d9170b85ff80b, 0x5a3c23e39c000000, 0x8e65137388122bcd,
 0xdd41bb36d259e000, 0x0aee5720ee830681, 0x1000000000000000, 0x172588ad4f5f0981,
 0x211e44f7d02c1000, 0x2ee56725f06e5c71, 0x41c21cb8e1000000,
#endif
};

JSValue jsBigintToString1(JSContext *context, JSValueConst value, int radix)
{
    if (value.tag() == JS_TAG_SHORT_BIG_INT) {
        char buffer[66];
        int length;
        length = i64toaRadix(buffer, value.asShortBigInt(), radix);
        return jsNewString8Length(context, buffer, length);
    } else {
        JSBigInt *r, *temporary = NULL;
        char *buffer, *q, *buf_end;
        int is_neg, n_bits, log2Radix, nDigits;
        BOOL isBinaryRadix;
        JSValue result;
        
        assert(value.tag() == JS_TAG_BIG_INT);
        r = (JSBigInt *)value.asPointer();
        if (r->length == 1 && r->tab[0] == 0) {
            /* '0' case */
            return jsNewString8Length(context, "0", 1);
        }
        isBinaryRadix = ((radix & (radix - 1)) == 0);
        is_neg = jsBigintSign(r);
        if (is_neg) {
            temporary = jsBigintNegative(context, r);
            if (!temporary)
                return JS_EXCEPTION;
            r = temporary;
        } else if (!isBinaryRadix) {
            /* need to modify 'r' */
            temporary = jsBigintNew(context, r->length);
            if (!temporary)
                return JS_EXCEPTION;
            memcpy(temporary->tab, r->tab, r->length * sizeof(r->tab[0]));
            r = temporary;
        }
        log2Radix = 31 - clz32(radix); /* floor(log2(radix)) */
        n_bits = r->length * JS_LIMB_BITS - jsLimbSafeClz(r->tab[r->length - 1]);
        /* n_digits is exact only if radix is a power of
           two. Otherwise it is >= the exact number of digits */
        nDigits = (n_bits + log2Radix - 1) / log2Radix;
        /* XXX: could directly build the JSString */
        buffer = (char *)context->Malloc(nDigits + is_neg + 1);
        if (!buffer) {
            context->Free(temporary);
            return JS_EXCEPTION;
        }
        q = buffer + nDigits + is_neg + 1;
        *--q = '\0';
        buf_end = q;
        if (!isBinaryRadix) {
            int length;
            jsLimbT radixBase, v;
            radixBase = radixBaseTable[radix - 2];
            length = r->length;
            for(;;) {
                /* remove leading zero limbs */
                while (length > 1 && r->tab[length - 1] == 0)
                    length--;
                if (length == 1 && r->tab[0] < radixBase) {
                    v = r->tab[0];
                    if (v != 0) {
                        q = jsU64toa(q, v, radix);
                    }
                    break;
                } else {
                    v = mpDiv1(r->tab, r->tab, length, radixBase, 0);
                    q = limbToA(q, v, radix, digitsPerLimbTable[radix - 2]);
                }
            }
        } else {
            int i, shift;
            unsigned int bitPosition, position, c;

            /* radix is a power of two */
            for(i = 0; i < nDigits; i++) {
                bitPosition = i * log2Radix;
                position = bitPosition / JS_LIMB_BITS;
                shift = bitPosition % JS_LIMB_BITS;
                c = r->tab[position] >> shift;
                if ((shift + log2Radix) > JS_LIMB_BITS &&
                    (position + 1) < r->length) {
                    c |= r->tab[position + 1] << (JS_LIMB_BITS - shift);
                }
                c &= (radix - 1);
                *--q = digits[c];
            }
        }
        if (is_neg)
            *--q = '-';
        context->Free(temporary);
        result = jsNewString8Length(context, q, buf_end - q);
        context->Free(buffer);
        return result;
    }
}

/* if possible transform a BigInt to short big and free it, otherwise
   return a normal bigint */
JSValue JS_CompactBigInt(JSContext *context, JSBigInt *p)
{
    JSValue result;
    if (p->length == 1 &&
        (jsSlimbT)p->tab[0] >= JS_SHORT_BIG_INT_MIN &&
        (jsSlimbT)p->tab[0] <= JS_SHORT_BIG_INT_MAX) {
        result = __JS_NewShortBigInt(context, (jsSlimbT)p->tab[0]);
        context->Free(p);
        return result;
    } else {
        return JS_MKPTR(JS_TAG_BIG_INT, p);
    }
}

/* accept Oo and Ob prefixes in addition to 0x prefix if radix = 0 */
#define ATOD_ACCEPT_BIN_OCT  (1 << 2)
/* accept O prefix as octal if radix == 0 and properly formed (Annex B) */
#define ATOD_ACCEPT_LEGACY_OCTAL  (1 << 4)
/* accept _ between digits as a digit separator */
#define ATOD_ACCEPT_UNDERSCORES  (1 << 5)
/* allow a suffix to override the type */
#define ATOD_ACCEPT_SUFFIX    (1 << 6)
/* default type */
#define ATOD_TYPE_MASK        (3 << 7)
#define ATOD_TYPE_FLOAT64     (0 << 7)
#define ATOD_TYPE_BIG_INT     (1 << 7)
