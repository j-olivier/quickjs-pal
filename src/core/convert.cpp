/*
 * QuickJS Javascript Engine
 *
 * number and string conversions
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

/* return an exception in case of memory error. Return JS_NAN if
   invalid syntax */
/* XXX: directly use js_atod() */
JSValue jsAtof(JSContext *context, const char *str, const char **pp,
                       int radix, int flags)
{
    const char *p, *pStart;
    int sep, is_neg;
    BOOL isFloat, hasLegacyOctal;
    int atodType = flags & ATOD_TYPE_MASK;
    char buf1[64], *buffer;
    int i, j, length;
    BOOL bufferAllocated = FALSE;
    JSValue value;
    JSATODTempMem atodMemory;

    /* optional separator between digits */
    sep = (flags & ATOD_ACCEPT_UNDERSCORES) ? '_' : 256;
    hasLegacyOctal = FALSE;

    p = str;
    pStart = p;
    is_neg = 0;
    if (p[0] == '+') {
        p++;
        pStart++;
        if (!(flags & ATOD_ACCEPT_PREFIX_AFTER_SIGN))
            goto noRadixPrefix;
    } else if (p[0] == '-') {
        p++;
        pStart++;
        is_neg = 1;
        if (!(flags & ATOD_ACCEPT_PREFIX_AFTER_SIGN))
            goto noRadixPrefix;
    }
    if (p[0] == '0') {
        if ((p[1] == 'x' || p[1] == 'X') &&
            (radix == 0 || radix == 16)) {
            p += 2;
            radix = 16;
        } else if ((p[1] == 'o' || p[1] == 'O') &&
                   radix == 0 && (flags & ATOD_ACCEPT_BIN_OCT)) {
            p += 2;
            radix = 8;
        } else if ((p[1] == 'b' || p[1] == 'B') &&
                   radix == 0 && (flags & ATOD_ACCEPT_BIN_OCT)) {
            p += 2;
            radix = 2;
        } else if ((p[1] >= '0' && p[1] <= '9') &&
                   radix == 0 && (flags & ATOD_ACCEPT_LEGACY_OCTAL)) {
            int i;
            hasLegacyOctal = TRUE;
            sep = 256;
            for (i = 1; (p[i] >= '0' && p[i] <= '7'); i++)
                continue;
            if (p[i] == '8' || p[i] == '9')
                goto noPrefix;
            p += 1;
            radix = 8;
        } else {
            goto noPrefix;
        }
        /* there must be a digit after the prefix */
        if (toDigit((uint8_t)*p) >= radix)
            goto fail;
    noPrefix: ;
    } else {
 noRadixPrefix:
        if (!(flags & ATOD_INT_ONLY) &&
            (atodType == ATOD_TYPE_FLOAT64) &&
            strstart(p, "Infinity", &p)) {
            double d = 1.0 / 0.0;
            if (is_neg)
                d = -d;
            value = context->NewFloat64(d);
            goto done;
        }
    }
    if (radix == 0)
        radix = 10;
    isFloat = FALSE;
    pStart = p;
    while (toDigit((uint8_t)*p) < radix
           ||  (*p == sep && (radix != 10 ||
                              p != pStart + 1 || p[-1] != '0') &&
                toDigit((uint8_t)p[1]) < radix)) {
        p++;
    }
    if (!(flags & ATOD_INT_ONLY) && radix == 10) {
        if (*p == '.' && (p > pStart || toDigit((uint8_t)p[1]) < radix)) {
            isFloat = TRUE;
            p++;
            if (*p == sep)
                goto fail;
            while (toDigit((uint8_t)*p) < radix ||
                   (*p == sep && toDigit((uint8_t)p[1]) < radix))
                p++;
        }
        if (p > pStart && (*p == 'e' || *p == 'E')) {
            const char *p1 = p + 1;
            isFloat = TRUE;
            if (*p1 == '+') {
                p1++;
            } else if (*p1 == '-') {
                p1++;
            }
            if (isDigit((uint8_t)*p1)) {
                p = p1 + 1;
                while (isDigit((uint8_t)*p) || (*p == sep && isDigit((uint8_t)p[1])))
                    p++;
            }
        }
    }
    if (p == pStart)
        goto fail;

    buffer = buf1;
    bufferAllocated = FALSE;
    length = p - pStart;
    if (unlikely((length + 2) > sizeof(buf1))) {
        buffer = (char *)context->runtime->Malloc(length + 2); /* no exception raised */
        if (!buffer)
            goto memoryError;
        bufferAllocated = TRUE;
    }
    /* remove the separators and the radix prefixes */
    j = 0;
    if (is_neg)
        buffer[j++] = '-';
    for (i = 0; i < length; i++) {
        if (pStart[i] != '_')
            buffer[j++] = pStart[i];
    }
    buffer[j] = '\0';

    if ((flags & ATOD_ACCEPT_SUFFIX) && *p == 'n') {
        p++;
        atodType = ATOD_TYPE_BIG_INT;
    }

    switch(atodType) {
    case ATOD_TYPE_FLOAT64:
        {
            double d;
            d = jsAtod(buffer, NULL, radix, isFloat ? 0 : JS_ATOD_INT_ONLY,
                        &atodMemory);
            /* return int or float64 */
            value = context->NewFloat64(d);
        }
        break;
    case ATOD_TYPE_BIG_INT:
        {
            JSBigInt *r;
            if (hasLegacyOctal || isFloat)
                goto fail;
            r = jsBigintFromString(context, buffer, radix);
            if (!r) {
                value = JS_EXCEPTION;
                goto done;
            }
            value = JS_CompactBigInt(context, r);
        }
        break;
    default:
        value = context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_atof: unhandled atod_type");
        goto done;
    }

done:
    if (bufferAllocated)
        context->runtime->Free(buffer);
    if (pp)
        *pp = p;
    return value;
 fail:
    value = JS_NAN;
    goto done;
 memoryError:
    value = context->ThrowOutOfMemory();
    goto done;
}

enum class JSToNumberHintEnum {
    TON_FLAG_NUMBER,
    TON_FLAG_NUMERIC,
};

static JSValue JS_ToNumberHintFree(JSContext *context, JSValue value,
                                   JSToNumberHintEnum flag)
{
    uint32_t tag;
    JSValue returnValue;

 redo:
    tag = value.normTag();
    switch((int)(tag)) {
    case JS_TAG_BIG_INT:
    case JS_TAG_SHORT_BIG_INT:
        if (flag != JSToNumberHintEnum::TON_FLAG_NUMERIC) {
            context->FreeValue(value);
            return context->ThrowTypeError("cannot convert bigint to number");
        }
        returnValue = value;
        break;
    case JS_TAG_FLOAT64:
    case JS_TAG_INT:
    case JS_TAG_EXCEPTION:
        returnValue = value;
        break;
    case JS_TAG_BOOL:
    case JS_TAG_NULL:
        returnValue = context->NewInt32(value.as_int());
        break;
    case JS_TAG_UNDEFINED:
        returnValue = JS_NAN;
        break;
    case JS_TAG_OBJECT:
        value = JS_ToPrimitiveFree(context, value, JS_HINT_NUMBER);
        if (JS_IsException(value))
            return JS_EXCEPTION;
        goto redo;
    case JS_TAG_STRING:
    case JS_TAG_STRING_ROPE:
        {
            const char *str;
            const char *p;
            size_t length;

            str = context->ToCStringLen(&length, value);
            context->FreeValue(value);
            if (!str)
                return JS_EXCEPTION;
            p = str;
            p += skipSpaces(p);
            if ((p - str) == length) {
                returnValue = context->NewInt32(0);
            } else {
                int flags = ATOD_ACCEPT_BIN_OCT;
                returnValue = jsAtof(context, p, &p, 0, flags);
                if (!JS_IsException(returnValue)) {
                    p += skipSpaces(p);
                    if ((p - str) != length) {
                        context->FreeValue(returnValue);
                        returnValue = JS_NAN;
                    }
                }
            }
            context->FreeCString(str);
        }
        break;
    case JS_TAG_SYMBOL:
        context->FreeValue(value);
        return context->ThrowTypeError("cannot convert symbol to number");
    default:
        context->FreeValue(value);
        returnValue = JS_NAN;
        break;
    }
    return returnValue;
}

static JSValue JS_ToNumberFree(JSContext *context, JSValue value)
{
    return JS_ToNumberHintFree(context, value, JSToNumberHintEnum::TON_FLAG_NUMBER);
}

static JSValue JS_ToNumericFree(JSContext *context, JSValue value)
{
    return JS_ToNumberHintFree(context, value, JSToNumberHintEnum::TON_FLAG_NUMERIC);
}

JSValue JS_ToNumeric(JSContext *context, JSValueConst value)
{
    return JS_ToNumericFree(context, context->DupValue(value));
}

__exception int __JS_ToFloat64Free(JSContext *context, double *pres,
                                          JSValue value)
{
    double d;
    uint32_t tag;
    
    value = JS_ToNumberFree(context, value);
    if (JS_IsException(value))
        goto fail;
    tag = value.normTag();
    switch(tag) {
    case JS_TAG_INT:
        d = value.as_int();
        break;
    case JS_TAG_FLOAT64:
        d = value.asFloat64();
        break;
    default:
        context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "__JS_ToFloat64Free: unhandled tag");
        goto fail;
    }
    *pres = d;
    return 0;
 fail:
    *pres = JS_FLOAT64_NAN;
    return -1;
}


int JSContext::ToFloat64(double *pres, JSValueConst value)
{
    JSContext *context = this;
    return JS_ToFloat64Free(context, pres, context->DupValue(value));
}

JSValue JS_ToNumber(JSContext *context, JSValueConst value)
{
    return JS_ToNumberFree(context, context->DupValue(value));
}

/* same as JS_ToNumber() but return 0 in case of NaN/Undefined */
__maybe_unused JSValue JS_ToIntegerFree(JSContext *context, JSValue value)
{
    uint32_t tag;
    JSValue returnValue;

 redo:
    tag = value.normTag();
    switch(tag) {
    case JS_TAG_INT:
    case JS_TAG_BOOL:
    case JS_TAG_NULL:
    case JS_TAG_UNDEFINED:
        returnValue = context->NewInt32(value.as_int());
        break;
    case JS_TAG_FLOAT64:
        {
            double d = value.asFloat64();
            if (isnan(d)) {
                returnValue = context->NewInt32(0);
            } else {
                /* convert -0 to +0 */
                d = trunc(d) + 0.0;
                returnValue = context->NewFloat64(d);
            }
        }
        break;
    default:
        value = JS_ToNumberFree(context, value);
        if (JS_IsException(value))
            return value;
        goto redo;
    }
    return returnValue;
}

/* Note: the integer value is satured to 32 bits */
static int JS_ToInt32SatFree(JSContext *context, int *pres, JSValue value)
{
    uint32_t tag;
    int returnValue;

 redo:
    tag = value.normTag();
    switch(tag) {
    case JS_TAG_INT:
    case JS_TAG_BOOL:
    case JS_TAG_NULL:
    case JS_TAG_UNDEFINED:
        returnValue = value.as_int();
        break;
    case JS_TAG_EXCEPTION:
        *pres = 0;
        return -1;
    case JS_TAG_FLOAT64:
        {
            double d = value.asFloat64();
            if (isnan(d)) {
                returnValue = 0;
            } else {
                if (d < INT32_MIN)
                    returnValue = INT32_MIN;
                else if (d > INT32_MAX)
                    returnValue = INT32_MAX;
                else
                    returnValue = (int)d;
            }
        }
        break;
    default:
        value = JS_ToNumberFree(context, value);
        if (JS_IsException(value)) {
            *pres = 0;
            return -1;
        }
        goto redo;
    }
    *pres = returnValue;
    return 0;
}

int JSContext::ToInt32Sat(int *pres, JSValueConst value)
{
    JSContext *context = this;
    return JS_ToInt32SatFree(context, pres, context->DupValue(value));
}

int JS_ToInt32Clamp(JSContext *context, int *pres, JSValueConst value,
                           int minimum, int maximum, int minimumOffset)
{
    int result = JS_ToInt32SatFree(context, pres, context->DupValue(value));
    if (result == 0) {
        if (*pres < minimum) {
            *pres += minimumOffset;
            if (*pres < minimum)
                *pres = minimum;
        } else {
            if (*pres > maximum)
                *pres = maximum;
        }
    }
    return result;
}


static int JS_ToInt64SatFree(JSContext *context, int64_t *pres, JSValue value,
                             BOOL returnValueFlags)
{
    uint32_t tag;
    int returnValue;
    
 redo:
    tag = value.normTag();
    switch(tag) {
    case JS_TAG_INT:
    case JS_TAG_BOOL:
    case JS_TAG_NULL:
        *pres = value.as_int();
        return 0;
    case JS_TAG_UNDEFINED:
        *pres = 0;
        if (returnValueFlags)
            return JS_TO_INT64_SAT_NAN;
        else
            return 0;
    case JS_TAG_EXCEPTION:
        *pres = 0;
        return -1;
    case JS_TAG_FLOAT64:
        {
            double d = value.asFloat64();
            if (isnan(d)) {
                *pres = 0;
                returnValue = JS_TO_INT64_SAT_NAN;
            } else {
                returnValue = 0;
                if (d < INT64_MIN) {
                    *pres = INT64_MIN;
                    if (!isfinite(d))
                        returnValue = JS_TO_INT64_SAT_INF;
                } else if (d >= 0x1p63) { /* must use INT64_MAX + 1 because INT64_MAX cannot be exactly represented as a double */
                    *pres = INT64_MAX;
                    if (!isfinite(d))
                        returnValue = JS_TO_INT64_SAT_INF;
                } else {
                    *pres = (int64_t)d;
                }
            }
        }
        if (returnValueFlags)
            return returnValue;
        else
            return 0;
    default:
        value = JS_ToNumberFree(context, value);
        if (JS_IsException(value)) {
            *pres = 0;
            return -1;
        }
        goto redo;
    }
}

int JS_ToInt64Sat(JSContext *context, int64_t *pres, JSValueConst value)
{
    return JS_ToInt64SatFree(context, pres, context->DupValue(value), FALSE);
}

/* same as JS_ToInt64Sat, but return additional flags */
int JS_ToInt64SatF(JSContext *context, int64_t *pres, JSValueConst value)
{
    return JS_ToInt64SatFree(context, pres, context->DupValue(value), TRUE);
}


int JS_ToInt64Clamp(JSContext *context, int64_t *pres, JSValueConst value,
                    int64_t minimum, int64_t maximum, int64_t negativeOffset)
{
    int result = JS_ToInt64SatFree(context, pres, context->DupValue(value), FALSE);
    if (result == 0) {
        if (*pres < 0)
            *pres += negativeOffset;
        if (*pres < minimum)
            *pres = minimum;
        else if (*pres > maximum)
            *pres = maximum;
    }
    return result;
}

/* Same as JS_ToInt32Free() but with a 64 bit result. Return (<0, 0)
   in case of exception */
static int JS_ToInt64Free(JSContext *context, int64_t *pres, JSValue value)
{
    uint32_t tag;
    int64_t returnValue;

 redo:
    tag = value.normTag();
    switch(tag) {
    case JS_TAG_INT:
    case JS_TAG_BOOL:
    case JS_TAG_NULL:
    case JS_TAG_UNDEFINED:
        returnValue = value.as_int();
        break;
    case JS_TAG_FLOAT64:
        {
            JSFloat64Union u;
            double d;
            int e;
            d = value.asFloat64();
            u.d = d;
            /* we avoid doing fmod(x, 2^64) */
            e = (u.u64 >> 52) & 0x7ff;
            if (likely(e <= (1023 + 62))) {
                /* fast case */
                returnValue = (int64_t)d;
            } else if (e <= (1023 + 62 + 53)) {
                uint64_t v;
                /* remainder modulo 2^64 */
                v = (u.u64 & (((uint64_t)1 << 52) - 1)) | ((uint64_t)1 << 52);
                returnValue = v << ((e - 1023) - 52);
                /* take the sign into account */
                if (u.u64 >> 63)
                    returnValue = -returnValue;
            } else {
                returnValue = 0; /* also handles NaN and +inf */
            }
        }
        break;
    default:
        value = JS_ToNumberFree(context, value);
        if (JS_IsException(value)) {
            *pres = 0;
            return -1;
        }
        goto redo;
    }
    *pres = returnValue;
    return 0;
}

int JSContext::ToInt64(int64_t *pres, JSValueConst value)
{
    JSContext *context = this;
    return JS_ToInt64Free(context, pres, context->DupValue(value));
}

int JSContext::ToInt64Ext(int64_t *pres, JSValueConst value)
{
    JSContext *context = this;
    if (context->IsBigInt(value))
        return context->ToBigInt64(pres, value);
    else
        return context->ToInt64(pres, value);
}

/* return (<0, 0) in case of exception */
int JS_ToInt32Free(JSContext *context, int32_t *pres, JSValue value)
{
    uint32_t tag;
    int32_t returnValue;

 redo:
    tag = value.normTag();
    switch(tag) {
    case JS_TAG_INT:
    case JS_TAG_BOOL:
    case JS_TAG_NULL:
    case JS_TAG_UNDEFINED:
        returnValue = value.as_int();
        break;
    case JS_TAG_FLOAT64:
        {
            JSFloat64Union u;
            double d;
            int e;
            d = value.asFloat64();
            u.d = d;
            /* we avoid doing fmod(x, 2^32) */
            e = (u.u64 >> 52) & 0x7ff;
            if (likely(e <= (1023 + 30))) {
                /* fast case */
                returnValue = (int32_t)d;
            } else if (e <= (1023 + 30 + 53)) {
                uint64_t v;
                /* remainder modulo 2^32 */
                v = (u.u64 & (((uint64_t)1 << 52) - 1)) | ((uint64_t)1 << 52);
                v = v << ((e - 1023) - 52 + 32);
                returnValue = v >> 32;
                /* take the sign into account */
                if (u.u64 >> 63)
                    returnValue = -returnValue;
            } else {
                returnValue = 0; /* also handles NaN and +inf */
            }
        }
        break;
    default:
        value = JS_ToNumberFree(context, value);
        if (JS_IsException(value)) {
            *pres = 0;
            return -1;
        }
        goto redo;
    }
    *pres = returnValue;
    return 0;
}

int JSContext::ToInt32(int32_t *pres, JSValueConst value)
{
    JSContext *context = this;
    return JS_ToInt32Free(context, pres, context->DupValue(value));
}


int JS_ToUint8ClampFree(JSContext *context, int32_t *pres, JSValue value)
{
    uint32_t tag;
    int result;

 redo:
    tag = value.normTag();
    switch(tag) {
    case JS_TAG_INT:
    case JS_TAG_BOOL:
    case JS_TAG_NULL:
    case JS_TAG_UNDEFINED:
        result = value.as_int();
        result = maximumInt(0, minimumInt(255, result));
        break;
    case JS_TAG_FLOAT64:
        {
            double d = value.asFloat64();
            if (isnan(d)) {
                result = 0;
            } else {
                if (d < 0)
                    result = 0;
                else if (d > 255)
                    result = 255;
                else
                    result = lrint(d);
            }
        }
        break;
    default:
        value = JS_ToNumberFree(context, value);
        if (JS_IsException(value)) {
            *pres = 0;
            return -1;
        }
        goto redo;
    }
    *pres = result;
    return 0;
}

__exception int JS_ToArrayLengthFree(JSContext *context, uint32_t *plen,
                                            JSValue value, BOOL isArrayConstructor)
{
    uint32_t tag, length;

    tag = value.tag();
    switch(tag) {
    case JS_TAG_INT:
    case JS_TAG_BOOL:
    case JS_TAG_NULL:
        {
            int v;
            v = value.as_int();
            if (v < 0)
                goto fail;
            length = v;
        }
        break;
    default:
        if (JS_TAG_IS_FLOAT64(tag)) {
            double d;
            d = value.asFloat64();
            if (!(d >= 0 && d <= UINT32_MAX))
                goto fail;
            length = (uint32_t)d;
            if (length != d)
                goto fail;
        } else {
            uint32_t len1;

            if (isArrayConstructor) {
                value = JS_ToNumberFree(context, value);
                if (JS_IsException(value))
                    return -1;
                /* cannot recurse because val is a number */
                if (JS_ToArrayLengthFree(context, &length, value, TRUE))
                    return -1;
            } else {
                /* legacy behavior: must do the conversion twice and compare */
                if (context->ToUint32(&length, value)) {
                    context->FreeValue(value);
                    return -1;
                }
                value = JS_ToNumberFree(context, value);
                if (JS_IsException(value))
                    return -1;
                /* cannot recurse because val is a number */
                if (JS_ToArrayLengthFree(context, &len1, value, FALSE))
                    return -1;
                if (len1 != length) {
                fail:
                    context->ThrowRangeError("invalid array length");
                    return -1;
                }
            }
        }
        break;
    }
    *plen = length;
    return 0;
}


BOOL isSafeInteger(double d)
{
    return isfinite(d) && floor(d) == d &&
        fabs(d) <= (double)MAX_SAFE_INTEGER;
}

int JSContext::ToIndex(uint64_t *plen, JSValueConst value)
{
    JSContext *context = this;
    int64_t v;
    if (JS_ToInt64Sat(context, &v, value))
        return -1;
    if (v < 0 || v > MAX_SAFE_INTEGER) {
        context->ThrowRangeError("invalid array index");
        *plen = 0;
        return -1;
    }
    *plen = v;
    return 0;
}

/* convert a value to a length between 0 and MAX_SAFE_INTEGER.
   return -1 for exception */
__exception int JS_ToLengthFree(JSContext *context, int64_t *plen,
                                       JSValue value)
{
    int result = JS_ToInt64Clamp(context, plen, value, 0, MAX_SAFE_INTEGER, 0);
    context->FreeValue(value);
    return result;
}

/* Note: can return an exception */
int JS_NumberIsInteger(JSContext *context, JSValueConst value)
{
    double d;
    if (!JS_IsNumber(value))
        return FALSE;
    if (unlikely(context->ToFloat64(&d, value)))
        return -1;
    return isfinite(d) && floor(d) == d;
}

static BOOL JS_NumberIsNegativeOrMinusZero(JSContext *context, JSValueConst value)
{
    uint32_t tag;

    tag = value.normTag();
    switch((int)(tag)) {
    case JS_TAG_INT:
        {
            int v;
            v = value.as_int();
            return (v < 0);
        }
    case JS_TAG_FLOAT64:
        {
            JSFloat64Union u;
            u.d = value.asFloat64();
            return (u.u64 >> 63);
        }
    case JS_TAG_SHORT_BIG_INT:
        return (value.asShortBigInt() < 0);
    case JS_TAG_BIG_INT:
        {
            JSBigInt *p = (JSBigInt *)value.asPointer();
            return jsBigintSign(p);
        }
    default:
        return FALSE;
    }
}

static JSValue jsBigintToString(JSContext *context, JSValueConst value)
{
    return jsBigintToString1(context, value, 10);
}

JSValue jsDtoa2(JSContext *context,
                        double d, int radix, int nDigits, int flags)
{
    char staticBuffer[128], *buffer, *tmp_buf;
    int length, lengthMaximum;
    JSValue result;
    JSDTOATempMem dtoaMemory;
    lengthMaximum = jsDtoaMaximumLength(d, radix, nDigits, flags);
    
    /* longer buffer may be used if radix != 10 */
    if (lengthMaximum > sizeof(staticBuffer) - 1) {
        tmp_buf = (char *)context->Malloc(lengthMaximum + 1);
        if (!tmp_buf)
            return JS_EXCEPTION;
        buffer = tmp_buf;
    } else {
        tmp_buf = NULL;
        buffer = staticBuffer;
    }
    length = jsDtoa(buffer, d, radix, nDigits, flags, &dtoaMemory);
    result = jsNewString8Length(context, buffer, length);
    context->Free(tmp_buf);
    return result;
}

static JSValue JS_ToStringInternal(JSContext *context, JSValueConst value, BOOL is_ToPropertyKey)
{
    uint32_t tag;
    char buffer[32];

    tag = value.normTag();
    switch((int)(tag)) {
    case JS_TAG_STRING:
        return context->DupValue(value);
    case JS_TAG_STRING_ROPE:
        return jsLinearizeStringRope(context, context->DupValue(value));
    case JS_TAG_INT:
        {
            size_t length;
            length = i32toa(buffer, value.as_int());
            return jsNewString8Length(context, buffer, length);
        }
        break;
    case JS_TAG_BOOL:
        return context->AtomToString(value.asBool() ?
                          JS_ATOM_true : JS_ATOM_false);
    case JS_TAG_NULL:
        return context->AtomToString(JS_ATOM_null);
    case JS_TAG_UNDEFINED:
        return context->AtomToString(JS_ATOM_undefined);
    case JS_TAG_EXCEPTION:
        return JS_EXCEPTION;
    case JS_TAG_OBJECT:
        {
            JSValue val1, returnValue;
            val1 = context->ToPrimitive(value, JS_HINT_STRING);
            if (JS_IsException(val1))
                return val1;
            returnValue = JS_ToStringInternal(context, val1, is_ToPropertyKey);
            context->FreeValue(val1);
            return returnValue;
        }
        break;
    case JS_TAG_FUNCTION_BYTECODE:
        return jsNewString8(context, CSTR("[function bytecode]"));
    case JS_TAG_SYMBOL:
        if (is_ToPropertyKey) {
            return context->DupValue(value);
        } else {
            return context->ThrowTypeError("cannot convert symbol to string");
        }
    case JS_TAG_FLOAT64:
        return jsDtoa2(context, value.asFloat64(), 10, 0,
                        JS_DTOA_FORMAT_FREE);
    case JS_TAG_SHORT_BIG_INT:
    case JS_TAG_BIG_INT:
        return jsBigintToString(context, value);
    default:
        return jsNewString8(context, CSTR("[unsupported type]"));
    }
}

JSValue JSContext::ToString(JSValueConst value)
{
    JSContext *context = this;
    return JS_ToStringInternal(context, value, FALSE);
}

JSValue JS_ToStringFree(JSContext *context, JSValue value)
{
    JSValue returnValue;
    returnValue = context->ToString(value);
    context->FreeValue(value);
    return returnValue;
}

JSValue JS_ToLocaleStringFree(JSContext *context, JSValue value,
                                     int argumentCount, JSValueConst *argumentValues)
{
    if (JS_IsUndefined(value) || JS_IsNull(value))
        return JS_ToStringFree(context, value);
    if (context->localeCallbacks) {
        JSValueConst localeArgumentValues[2];
        localeArgumentValues[0] = (argumentCount > 0) ? argumentValues[0] : JS_UNDEFINED;
        localeArgumentValues[1] = (argumentCount > 1) ? argumentValues[1] : JS_UNDEFINED;
        return JS_InvokeFree(context, value, JS_ATOM_toLocaleString, 2, localeArgumentValues);
    } else {
        return JS_InvokeFree(context, value, JS_ATOM_toLocaleString, 0, NULL);
    }
}

JSValue JSContext::ToPropertyKey(JSValueConst value)
{
    JSContext *context = this;
    return JS_ToStringInternal(context, value, TRUE);
}

JSValue JS_ToStringCheckObject(JSContext *context, JSValueConst value)
{
    uint32_t tag = value.tag();
    if (tag == JS_TAG_NULL || tag == JS_TAG_UNDEFINED)
        return context->ThrowTypeError("null or undefined are forbidden");
    return context->ToString(value);
}

static void jsPrintValue(JSPrintValueState *s, JSValueConst value);
