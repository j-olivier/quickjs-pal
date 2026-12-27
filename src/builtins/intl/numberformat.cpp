/*
 * QuickJS Intl.NumberFormat implementation
 */

#include <string.h>
#include <ctype.h>
#include <math.h>

#include "internal.h"
#include "util/cutils.h"
#include "intl_private.h"

JSClassID jsNumberformatClassId;
/* ---- Forward declarations ---- */
typedef struct JSNumberFormatData JSNumberFormatData;

/* ---- Normalized Intl Mathematical Value ---- */

typedef enum {
    INTL_MV_NORMAL = 0,
    INTL_MV_INFINITY,
    INTL_MV_NAN,
} IntlMVKind;

typedef struct {
    IntlMVKind kind;
    int sign;        /* 1 = negative, 0 = positive (applies to normal and infinity) */
    char *digits;    /* normalized digits: no leading zeros, no trailing zeros,
                        "0" for zero values */
    int num_digits;
    int exponent;    /* decimal exponent: value = digits_as_int * 10^exponent */
} IntlMV;

/* Sanctioned simple unit identifiers per ECMA-402 Table 2 */
const CString sanctionedSimpleUnits[] = {
    CSTR("acre"), CSTR("bit"), CSTR("byte"), CSTR("celsius"), CSTR("centimeter"), CSTR("day"), CSTR("degree"),
    CSTR("fahrenheit"), CSTR("fluid-ounce"), CSTR("foot"), CSTR("gallon"), CSTR("gigabit"), CSTR("gigabyte"),
    CSTR("gram"), CSTR("hectare"), CSTR("hour"), CSTR("inch"), CSTR("kilobit"), CSTR("kilobyte"), CSTR("kilogram"),
    CSTR("kilometer"), CSTR("liter"), CSTR("megabit"), CSTR("megabyte"), CSTR("meter"), CSTR("microsecond"),
    CSTR("mile"), CSTR("mile-scandinavian"), CSTR("milliliter"), CSTR("millimeter"), CSTR("millisecond"),
    CSTR("minute"), CSTR("month"), CSTR("nanosecond"), CSTR("ounce"), CSTR("percent"), CSTR("petabyte"),
    CSTR("pound"), CSTR("second"), CSTR("stone"), CSTR("terabit"), CSTR("terabyte"), CSTR("week"), CSTR("yard"), CSTR("year"),
};
const int sanctionedSimpleUnitsCount = countof(sanctionedSimpleUnits);

static int isSanctionedSimpleUnit(const char *str)
{
    int i, n = countof(sanctionedSimpleUnits);
    for (i = 0; i < n; i++) {
        if (sanctionedSimpleUnits[i].EqualsNul(str))
            return 1;
    }
    return 0;
}

/* Validate unit identifier per ECMA-402 IsWellFormedUnitIdentifier */
static int isWellFormedUnitIdentifier(const char *str)
{
    const char *p = str;
    char buffer[64];
    int length;
    
    if (!str || !str[0])
        return 0;
    
    /* Check for compound unit: split on -per- */
    p = strstr(str, "-per-");
    if (p) {
        length = (int)(p - str);
        if ((size_t)length >= sizeof(buffer)) return 0;
        memcpy(buffer, str, (size_t)length);
        buffer[length] = '\0';
        if (!isSanctionedSimpleUnit(buffer))
            return 0;
        if (!isSanctionedSimpleUnit(p + 5))
            return 0;
        return 1;
    }
    
    return isSanctionedSimpleUnit(str);
}

static void intlMathValueFree(JSContext *context, IntlMV *mv)
{
    jsFree(context, mv->digits);
    mv->digits = NULL;
}

/* Parse a decimal string (as returned by Number::toString or BigInt::toString)
   into normalized IntlMV form.  Handles forms like:
     "0", "123", "1.23", "1.23e+10", "1.23e-10", "-1.5e+3"
   Returns 0 on success, -1 on parse error. */
static int intlMathValueParse(JSContext *context, IntlMV *mv, const char *str)
{
    const char *p = str;
    int neg = 0;
    char *buffer;
    int bufferLength;
    int exp = 0;

    /* Skip leading whitespace */
    while (isspace((unsigned char)*p)) p++;
    /* Skip trailing whitespace will be handled by the final *p != '\0' check */

    mv->kind = INTL_MV_NORMAL;
    mv->sign = 0;
    mv->digits = NULL;
    mv->num_digits = 0;
    mv->exponent = 0;

    if (*p == '-') {
        neg = 1;
        p++;
    } else if (*p == '+') {
        p++;
    }

    /* Read integer part (including leading zeros) */
    const char *int_start = p;
    while (isdigit((unsigned char)*p)) p++;
    int intLength = (int)(p - int_start);

    /* Read fraction part */
    int fracCount = 0;
    const char *fracStart = NULL;
    if (*p == '.') {
        p++;
        fracStart = p;
        while (isdigit((unsigned char)*p)) p++;
        fracCount = (int)(p - fracStart);
    }

    /* Read optional exponent */
    if (*p == 'e' || *p == 'E') {
        p++;
        int expNegative = 0;
        if (*p == '+') p++;
        else if (*p == '-') { expNegative = 1; p++; }
        int expValue = 0;
        while (isdigit((unsigned char)*p)) {
            expValue = expValue * 10 + (*p - '0');
            p++;
        }
        if (expNegative) expValue = -expValue;
        exp += expValue;
    }

    /* Skip trailing whitespace */
    while (isspace((unsigned char)*p)) p++;

    if (*p != '\0') {
        mv->kind = INTL_MV_NAN;
        return 0;
    }

    /* Build full digit buffer (integer + fraction, no stripping yet) */
    bufferLength = intLength + fracCount;
    if (bufferLength == 0) {
        mv->sign = neg;
        mv->digits = context->Strdup(CSTR("0"));
        mv->num_digits = 1;
        mv->exponent = 0;
        return 0;
    }

    buffer = (char*)jsMalloc(context, (size_t)bufferLength + 1);
    if (!buffer) return -1;
    memcpy(buffer, int_start, (size_t)intLength);
    if (fracCount > 0)
        memcpy(buffer + intLength, fracStart, (size_t)fracCount);
    buffer[bufferLength] = '\0';

    /* Base exponent: decimal point is after int_len digits */
    exp -= fracCount;

    /* Strip leading zeros (no exponent adjustment needed) */
    {
        int i = 0;
        while (i < bufferLength && buffer[i] == '0') i++;
        if (i == bufferLength) {
            /* All zeros */
            jsFree(context, buffer);
            mv->sign = neg;
            mv->digits = context->Strdup(CSTR("0"));
            mv->num_digits = 1;
            mv->exponent = 0;
            return 0;
        }
        if (i > 0) {
            memmove(buffer, buffer + i, (size_t)(bufferLength - i + 1));
            bufferLength -= i;
        }
    }

    /* Strip trailing zeros (adjust exponent) */
    {
        int k = (int)(bufferLength - 1);
        while (k > 0 && buffer[k] == '0') k--;
        if (k < bufferLength - 1) {
            int dropped = (int)(bufferLength - 1 - k);
            buffer[k + 1] = '\0';
            bufferLength = k + 1;
            exp += dropped;
        }
    }

    mv->sign = neg;
    mv->digits = buffer;
    mv->num_digits = bufferLength;
    mv->exponent = exp;
    return 0;
}

/* Initialize IntlMV from a JSValue following ToIntlMathematicalValue.
   Returns 0 on success, -1 on error (exception set in ctx). */
static int intlMathValueInitializeFromValue(JSContext *context, JSValueConst value, IntlMV *mv)
{
    JSValue prim;
    const char *str;
    double d;
    int returnValue;

    mv->kind = INTL_MV_NORMAL;
    mv->sign = 0;
    mv->digits = NULL;
    mv->num_digits = 0;
    mv->exponent = 0;

    /* Step 1: ToPrimitive(value, number) */
    prim = context->ToPrimitive(value, JS_HINT_NUMBER);
    if (JS_IsException(prim))
        return -1;

    if (context->IsBigInt(prim)) {
        /* Step 2: BigInt path */
        str = context->ToCString(prim);
        context->FreeValue(prim);
        if (!str) return -1;
        returnValue = intlMathValueParse(context, mv, str);
        context->FreeCString(str);
        return returnValue;
    }

    if (JS_IsString(prim)) {
        /* Step 3: String path */
        str = context->ToCString(prim);
        context->FreeValue(prim);
        if (!str) return -1;
        if (strcmp(str, "NaN") == 0) {
            mv->kind = INTL_MV_NAN;
            context->FreeCString(str);
            return 0;
        }
        if (strcmp(str, "Infinity") == 0) {
            mv->kind = INTL_MV_INFINITY;
            context->FreeCString(str);
            return 0;
        }
        if (strcmp(str, "-Infinity") == 0) {
            mv->kind = INTL_MV_INFINITY;
            mv->sign = 1;
            context->FreeCString(str);
            return 0;
        }
        returnValue = intlMathValueParse(context, mv, str);
        context->FreeCString(str);
        return returnValue;
    }

    /* Step 4: ToNumber(primValue) then Number::toString(x, 10) */
    if (context->ToFloat64(&d, prim)) {
        context->FreeValue(prim);
        return -1;
    }
    context->FreeValue(prim);

    if (isnan(d)) {
        mv->kind = INTL_MV_NAN;
        return 0;
    }
    if (isinf(d)) {
        mv->kind = INTL_MV_INFINITY;
        mv->sign = (d < 0) ? 1 : 0;
        return 0;
    }

    /* Detect negative zero */
    if (signbit(d) && d == 0.0) {
        mv->sign = 1;
        mv->digits = context->Strdup(CSTR("0"));
        if (!mv->digits)
            return -1;
        mv->num_digits = 1;
        mv->exponent = 0;
        return 0;
    }

    {
        JSValue temporary = context->NewFloat64(d);
        str = context->ToCString(temporary);
        context->FreeValue(temporary);
        if (!str) return -1;
        returnValue = intlMathValueParse(context, mv, str);
        context->FreeCString(str);
        return returnValue;
    }
}

/* Format a normal IntlMV in standard notation.
   Returns a JSValue string on success, JS_EXCEPTION on error. */

/* Compute N mod M where N is a decimal digit string.  M must be positive. */
static int64_t intlMathValueModString(const char *digits, int num_digits, int64_t M)
{
    int64_t rem = 0;
    int i;
    for (i = 0; i < num_digits; i++) {
        rem = (rem * 10 + (digits[i] - '0')) % M;
    }
    return rem;
}

/* Add small positive integer v to a digit string (in-place).
   Returns 0 on success, -1 if overflow (all 9s → would need an extra digit). */
static int intlMathValueAddSmallInplace(char *d, int length, int64_t v)
{
    int i;
    for (i = length - 1; i >= 0 && v > 0; i--) {
        int digit = (int)(d[i] - '0');
        int add = (int)(v % 10);
        v /= 10;
        digit += add;
        if (digit >= 10) {
            digit -= 10;
            if (i == 0)
                return -1;
            d[i - 1]++;
        }
        d[i] = (char)(digit + '0');
    }
    /* Propagate carries leftwards */
    for (i = length - 1; i >= 0; i--) {
        if (d[i] > '9') {
            if (i == 0)
                return -1;
            d[i] -= 10;
            d[i - 1]++;
        }
    }
    return 0;
}

/* Subtract small positive integer v from a digit string (in-place).
   Returns 0 on success, -1 if underflow (would go negative). */
static int intlMathValueSubtractSmallInplace(char *d, int length, int64_t v)
{
    int i;
    for (i = length - 1; i >= 0 && v > 0; i--) {
        int digit = (int)(d[i] - '0');
        int sub = (int)(v % 10);
        v /= 10;
        digit -= sub;
        if (digit < 0) {
            digit += 10;
            if (i == 0)
                return -1;
            d[i - 1]--;
        }
        d[i] = (char)(digit + '0');
    }
    /* Propagate borrows leftwards */
    for (i = length - 1; i >= 0; i--) {
        if (d[i] < '0') {
            if (i == 0)
                return -1;
            d[i] += 10;
            d[i - 1]--;
        }
    }
    return 0;
}

enum {
    NF_STYLE_DECIMAL = 0,
    NF_STYLE_PERCENT,
    NF_STYLE_CURRENCY,
    NF_STYLE_UNIT,
};
static const CString numberFormatStyleNames[] = {CSTR("decimal"), CSTR("percent"), CSTR("currency"), CSTR("unit")};

enum {
    NF_GROUPING_AUTO = 0,
    NF_GROUPING_MIN2,
    NF_GROUPING_ALWAYS,
    NF_GROUPING_FALSE_BOOL,
};
static const CString numberFormatGroupingNames[] = {CSTR("auto"), CSTR("min2"), CSTR("always")};

enum {
    NF_NOTATION_STANDARD = 0,
    NF_NOTATION_SCIENTIFIC,
    NF_NOTATION_ENGINEERING,
    NF_NOTATION_COMPACT,
};
static const CString numberFormatNotationNames[] = {CSTR("standard"), CSTR("scientific"), CSTR("engineering"), CSTR("compact")};

enum {
    NF_CURRENCYDISPLAY_CODE = 0,
    NF_CURRENCYDISPLAY_SYMBOL,
    NF_CURRENCYDISPLAY_NARROW,
    NF_CURRENCYDISPLAY_NAME,
};
static const CString numberFormatCurrencydisplayNames[] = {CSTR("code"), CSTR("symbol"), CSTR("narrowSymbol"), CSTR("name")};

enum {
    NF_CURRENCYSIGN_STANDARD = 0,
    NF_CURRENCYSIGN_ACCOUNTING,
};
static const CString numberFormatCurrencysignNames[] = {CSTR("standard"), CSTR("accounting")};

enum {
    NF_UNITDISPLAY_SHORT = 0,
    NF_UNITDISPLAY_NARROW,
    NF_UNITDISPLAY_LONG,
};
static const CString numberFormatUnitdisplayNames[] = {CSTR("short"), CSTR("narrow"), CSTR("long")};

enum {
    NF_SIGNDISPLAY_AUTO = 0,
    NF_SIGNDISPLAY_NEVER,
    NF_SIGNDISPLAY_ALWAYS,
    NF_SIGNDISPLAY_EXCEPTZERO,
    NF_SIGNDISPLAY_NEGATIVE,
};
static const CString numberFormatSigndisplayNames[] = {CSTR("auto"), CSTR("never"), CSTR("always"), CSTR("exceptZero"), CSTR("negative")};

enum {
    NF_ROUNDINGMODE_CEIL = 0,
    NF_ROUNDINGMODE_FLOOR,
    NF_ROUNDINGMODE_EXPAND,
    NF_ROUNDINGMODE_TRUNC,
    NF_ROUNDINGMODE_HALFCEIL,
    NF_ROUNDINGMODE_HALFFLOOR,
    NF_ROUNDINGMODE_HALFEXPAND,
    NF_ROUNDINGMODE_HALFTRUNC,
    NF_ROUNDINGMODE_HALFEVEN,
};
static const CString numberFormatRoundingmodeNames[] = {CSTR("ceil"), CSTR("floor"), CSTR("expand"), CSTR("trunc"), CSTR("halfCeil"), CSTR("halfFloor"), CSTR("halfExpand"), CSTR("halfTrunc"), CSTR("halfEven")};

enum {
    NF_ROUNDINGPRIORITY_AUTO = 0,
    NF_ROUNDINGPRIORITY_MOREPRECISION,
    NF_ROUNDINGPRIORITY_LESSPRECISION,
};
static const CString numberFormatRoundingpriorityNames[] = {CSTR("auto"), CSTR("morePrecision"), CSTR("lessPrecision")};

enum {
    NF_TRAILINGZERO_AUTO = 0,
    NF_TRAILINGZERO_STRIPIFINTEGER,
};
static const CString numberFormatTrailingzeroNames[] = {CSTR("auto"), CSTR("stripIfInteger")};

enum {
    NF_COMPACT_SHORT = 0,
    NF_COMPACT_LONG,
    NF_COMPACT_UNSET,
};
static const CString numberFormatCompactNames[] = {CSTR("short"), CSTR("long")};

/* Compute parity of last quotient digit when dividing decimal string by divisor.
   Used for half-even rounding tie-breaking. */
static int stringQuotientParity(const char *str, int length, int64_t divisor)
{
    int64_t rem = 0;
    int i;
    int qParity = 0;
    for (i = 0; i < length; i++) {
        rem = rem * 10 + (str[i] - '0');
        int64_t qDigit = rem / divisor;
        rem = rem % divisor;
        qParity = qDigit & 1;
    }
    return qParity;
}

/* Round IntlMV to fraction-digit constraints.
   Handles maxFD/minFD, roundingIncrement, and all rounding modes.
   Returns 0 on success, -1 on error. */
static int intlMathValueRoundFraction(JSContext *context, IntlMV *mv, int maxFD, int minFD,
                                   int roundingIncrement, int roundingMode)
{
    int64_t M, rem, addValue;
    int scale, k, i, round_up;
    char *scaledDigits;
    int scaledLength;
    int isPositive;

    if (mv->kind != INTL_MV_NORMAL)
        return 0;
    if (mv->num_digits == 1 && mv->digits[0] == '0') {
        mv->exponent = -maxFD;
        return 0;
    }

    isPositive = !mv->sign;
    scale = mv->exponent + maxFD;

    if (scale >= 0) {
        k = 0;
        scaledLength = mv->num_digits + scale;
        scaledDigits = (char*)jsMalloc(context, (size_t)scaledLength + 1);
        if (!scaledDigits) return -1;
        memcpy(scaledDigits, mv->digits, (size_t)mv->num_digits);
        for (i = 0; i < scale; i++)
            scaledDigits[mv->num_digits + i] = '0';
        scaledDigits[scaledLength] = '\0';
    } else {
        k = -scale;
        scaledLength = mv->num_digits;
        scaledDigits = context->Strdup(CString::FromNul(mv->digits, CSTRING_MAX_LEN));
        if (!scaledDigits) return -1;
    }

    /* Compute M = roundingIncrement * 10^k */
    M = roundingIncrement;
    for (i = 0; i < k; i++) {
        if (M > INT64_MAX / 10) {
            /* M overflows int64_t: handle with string logic */
            if (roundingIncrement > 1 || scaledLength < k) {
                /* Number is tiny compared to rounding unit: round to zero */
                jsFree(context, scaledDigits);
                jsFree(context, mv->digits);
                mv->digits = context->Strdup(CSTR("0"));
                mv->num_digits = 1;
                mv->exponent = -maxFD;
                return 0;
            }
            /* roundingIncrement == 1 and scaled_len >= k */
            {
                int prefix_len = (int)(scaledLength - k);
                const char *remainderStart = scaledDigits + prefix_len;
                int remainderIsZero = 1;
                int remainderIsGreater = 0;
                int remainderIsTie = 0;
                int j;
                for (j = 0; j < k; j++) {
                    if (remainderStart[j] != '0') {
                        remainderIsZero = 0;
                        break;
                    }
                }
                if (!remainderIsZero) {
                    if (remainderStart[0] > '5') {
                        remainderIsGreater = 1;
                    } else if (remainderStart[0] < '5') {
                        remainderIsGreater = 0;
                    } else {
                        /* first digit is '5', check remaining */
                        int laterNonzero = 0;
                        for (j = 1; j < k; j++) {
                            if (remainderStart[j] != '0') {
                                laterNonzero = 1;
                                break;
                            }
                        }
                        if (laterNonzero)
                            remainderIsGreater = 1;
                        else
                            remainderIsTie = 1;
                    }
                }
                /* Determine round_up based on roundingMode */
                if (remainderIsZero) {
                    round_up = 0;
                } else {
                    switch (roundingMode) {
                    case NF_ROUNDINGMODE_CEIL:
                        round_up = isPositive;
                        break;
                    case NF_ROUNDINGMODE_FLOOR:
                        round_up = !isPositive;
                        break;
                    case NF_ROUNDINGMODE_EXPAND:
                        round_up = 1;
                        break;
                    case NF_ROUNDINGMODE_TRUNC:
                        round_up = 0;
                        break;
                    case NF_ROUNDINGMODE_HALFCEIL:
                        if (remainderIsGreater) round_up = 1;
                        else if (remainderIsTie) round_up = isPositive;
                        else round_up = 0;
                        break;
                    case NF_ROUNDINGMODE_HALFFLOOR:
                        if (remainderIsGreater) round_up = 1;
                        else if (remainderIsTie) round_up = !isPositive;
                        else round_up = 0;
                        break;
                    case NF_ROUNDINGMODE_HALFEXPAND:
                        if (remainderIsGreater || remainderIsTie) round_up = 1;
                        else round_up = 0;
                        break;
                    case NF_ROUNDINGMODE_HALFTRUNC:
                        if (remainderIsGreater) round_up = 1;
                        else round_up = 0;
                        break;
                    case NF_ROUNDINGMODE_HALFEVEN:
                        if (remainderIsGreater) round_up = 1;
                        else if (remainderIsTie) {
                            /* q = floor(scaled_value / M). M = 10^k, q = prefix as integer. */
                            /* Check if prefix is odd */
                            int prefixOdd = 0;
                            if (prefix_len > 0) {
                                /* check last digit of prefix */
                                prefixOdd = (scaledDigits[prefix_len - 1] - '0') & 1;
                            }
                            round_up = prefixOdd;
                        } else {
                            round_up = 0;
                        }
                        break;
                    default:
                        round_up = 0;
                    }
                }
                if (round_up) {
                    /* Add 10^k - rem: zero out suffix, increment prefix */
                    char *newDigits;
                    int j2;
                    if (prefix_len == 0) {
                        newDigits = (char*)jsMalloc(context, 2);
                        if (!newDigits) { jsFree(context, scaledDigits); return -1; }
                        newDigits[0] = '1';
                        newDigits[1] = '\0';
                    } else {
                        newDigits = (char*)jsMalloc(context, (size_t)prefix_len + 1);
                        if (!newDigits) { jsFree(context, scaledDigits); return -1; }
                        memcpy(newDigits, scaledDigits, (size_t)prefix_len);
                        newDigits[prefix_len] = '\0';
                        for (j2 = prefix_len - 1; j2 >= 0; j2--) {
                            if (newDigits[j2] == '9') {
                                newDigits[j2] = '0';
                            } else {
                                newDigits[j2]++;
                                break;
                            }
                        }
                        if (j2 < 0) {
                            jsFree(context, newDigits);
                            newDigits = (char*)jsMalloc(context, (size_t)prefix_len + 2);
                            if (!newDigits) { jsFree(context, scaledDigits); return -1; }
                            newDigits[0] = '1';
                            for (j2 = 0; j2 < prefix_len; j2++)
                                newDigits[j2 + 1] = '0';
                            newDigits[prefix_len + 1] = '\0';
                        }
                    }
                    jsFree(context, scaledDigits);
                    jsFree(context, mv->digits);
                    mv->digits = newDigits;
                    mv->num_digits = (int)strlen(newDigits);
                    mv->exponent = -maxFD;
                } else {
                    char *newDigits;
                    if (prefix_len == 0) {
                        newDigits = context->Strdup(CSTR("0"));
                    } else {
                        newDigits = (char*)jsMalloc(context, (size_t)prefix_len + 1);
                        if (!newDigits) { jsFree(context, scaledDigits); return -1; }
                        memcpy(newDigits, scaledDigits, (size_t)prefix_len);
                        newDigits[prefix_len] = '\0';
                    }
                    jsFree(context, scaledDigits);
                    jsFree(context, mv->digits);
                    mv->digits = newDigits;
                    mv->num_digits = (int)strlen(newDigits);
                    if (mv->num_digits == 1 && mv->digits[0] == '0')
                        mv->exponent = 0;
                    else
                        mv->exponent = -maxFD;
                }
            }
            return 0;
        }
        M *= 10;
    }

    rem = intlMathValueModString(scaledDigits, scaledLength, M);

    if (rem == 0) {
        round_up = 0;
    } else {
        int isGreater, isTie;
        /* Safe comparison without overflow */
        if (M % 2 == 1) {
            /* M is odd: tie is impossible */
            isTie = 0;
            isGreater = (rem > M / 2);
        } else {
            isTie = (rem == M / 2);
            isGreater = (rem > M / 2);
        }
        switch (roundingMode) {
        case NF_ROUNDINGMODE_CEIL:
            round_up = isPositive;
            break;
        case NF_ROUNDINGMODE_FLOOR:
            round_up = !isPositive;
            break;
        case NF_ROUNDINGMODE_EXPAND:
            round_up = 1;
            break;
        case NF_ROUNDINGMODE_TRUNC:
            round_up = 0;
            break;
        case NF_ROUNDINGMODE_HALFCEIL:
            if (isGreater) round_up = 1;
            else if (isTie) round_up = isPositive;
            else round_up = 0;
            break;
        case NF_ROUNDINGMODE_HALFFLOOR:
            if (isGreater) round_up = 1;
            else if (isTie) round_up = !isPositive;
            else round_up = 0;
            break;
        case NF_ROUNDINGMODE_HALFEXPAND:
            if (isGreater || isTie) round_up = 1;
            else round_up = 0;
            break;
        case NF_ROUNDINGMODE_HALFTRUNC:
            if (isGreater) round_up = 1;
            else round_up = 0;
            break;
        case NF_ROUNDINGMODE_HALFEVEN:
            if (isGreater) {
                round_up = 1;
            } else if (isTie) {
                int qParity = stringQuotientParity(scaledDigits, scaledLength, M);
                round_up = qParity;
            } else {
                round_up = 0;
            }
            break;
        default:
            round_up = 0;
        }
    }

    if (round_up) {
        addValue = M - rem;
        if (intlMathValueAddSmallInplace(scaledDigits, scaledLength, addValue) < 0) {
            jsFree(context, scaledDigits);
            scaledLength++;
            scaledDigits = (char*)jsMalloc(context, (size_t)scaledLength + 1);
            if (!scaledDigits) return -1;
            scaledDigits[0] = '1';
            for (i = 1; i < scaledLength; i++)
                scaledDigits[i] = '0';
            scaledDigits[scaledLength] = '\0';
        }
    } else {
        if (rem > 0) {
            if (intlMathValueSubtractSmallInplace(scaledDigits, scaledLength, rem) < 0) {
                jsFree(context, scaledDigits);
                return -1;
            }
        }
    }

    /* Strip leading zeros */
    i = 0;
    while (i < scaledLength && scaledDigits[i] == '0') i++;
    if (i == scaledLength) {
        jsFree(context, scaledDigits);
        jsFree(context, mv->digits);
        mv->digits = context->Strdup(CSTR("0"));
        mv->num_digits = 1;
        mv->exponent = -maxFD;
        return 0;
    }
    if (i > 0) {
        memmove(scaledDigits, scaledDigits + i, (size_t)(scaledLength - i + 1));
        scaledLength -= i;
    }

    /* For scale < 0, drop last k zeros (result is multiple of 10^k) */
    if (k > 0) {
        scaledLength -= k;
        scaledLength = maximumInt(scaledLength, 0); /* XXX: fail safe */
        scaledDigits[scaledLength] = '\0';
    }

    jsFree(context, mv->digits);
    mv->digits = scaledDigits;
    mv->num_digits = scaledLength;
    mv->exponent = -maxFD;

    /* Pad to minimumFractionDigits */
    {
        int currentFrac = (mv->exponent < 0) ? -mv->exponent : 0;
        if (currentFrac < minFD) {
            int pad = (int)(minFD - currentFrac);
            int new_len = mv->num_digits + pad;
            char *newDirect = (char*)jsMalloc(context, (size_t)new_len + 1);
            if (!newDirect) return -1;
            memcpy(newDirect, mv->digits, (size_t)mv->num_digits);
            for (i = 0; i < pad; i++)
                newDirect[mv->num_digits + i] = '0';
            newDirect[new_len] = '\0';
            jsFree(context, mv->digits);
            mv->digits = newDirect;
            mv->num_digits = new_len;
            mv->exponent = -minFD;
        }
    }

    return 0;
}

/* Round IntlMV to significant-digit constraints.
   Handles maxSD/minSD and all rounding modes.
   Returns 0 on success, -1 on error. */
static int intlMathValueRoundSignificant(JSContext *context, IntlMV *mv, int maxSD, int minSD,
                                      int roundingMode)
{
    int64_t M, rem, addValue;
    int drop, i, round_up;
    char *scaledDigits;
    int scaledLength;
    int isPositive;
    int bigDrop = 0;

    if (mv->kind != INTL_MV_NORMAL)
        return 0;
    if (mv->num_digits == 1 && mv->digits[0] == '0') {
        /* Zero: pad to minSD if needed */
        if (minSD > 1) {
            int pad = (int)(minSD - 1);
            int new_len = 1 + pad;
            char *newDirect = (char*)jsMalloc(context, (size_t)new_len + 1);
            if (!newDirect) return -1;
            newDirect[0] = '0';
            for (i = 0; i < pad; i++)
                newDirect[1 + i] = '0';
            newDirect[new_len] = '\0';
            jsFree(context, mv->digits);
            mv->digits = newDirect;
            mv->num_digits = new_len;
            mv->exponent = -(minSD - 1);
        }
        return 0;
    }

    isPositive = !mv->sign;
    drop = mv->num_digits - maxSD;

    if (drop <= 0) {
        /* No rounding needed, but may need to pad for minSD */
        if (mv->num_digits < minSD) {
            int pad = (int)(minSD - mv->num_digits);
            int new_len = mv->num_digits + pad;
            char *newDirect = (char*)jsMalloc(context, (size_t)new_len + 1);
            if (!newDirect) return -1;
            memcpy(newDirect, mv->digits, (size_t)mv->num_digits);
            for (i = 0; i < pad; i++)
                newDirect[mv->num_digits + i] = '0';
            newDirect[new_len] = '\0';
            jsFree(context, mv->digits);
            mv->digits = newDirect;
            mv->num_digits = new_len;
            mv->exponent = mv->exponent - pad;
        }
        return 0;
    }

    /* Round the coefficient to nearest multiple of 10^drop */
    scaledLength = mv->num_digits;
    scaledDigits = context->Strdup(CString::FromNul(mv->digits, CSTRING_MAX_LEN));
    if (!scaledDigits) return -1;

    M = 1;
    for (i = 0; i < drop; i++) {
        if (M > INT64_MAX / 10) {
            /* M overflows int64_t */
            int prefix_len = (int)(scaledLength - drop);
            if (prefix_len <= 0) {
                jsFree(context, scaledDigits);
                jsFree(context, mv->digits);
                mv->digits = context->Strdup(CSTR("0"));
                mv->num_digits = 1;
                mv->exponent = 0;
                return 0;
            }
            {
                const char *remainderStart = scaledDigits + prefix_len;
                int remainderIsZero = 1;
                int remainderIsGreater = 0;
                int remainderIsTie = 0;
                int j;
                for (j = 0; j < drop; j++) {
                    if (remainderStart[j] != '0') {
                        remainderIsZero = 0;
                        break;
                    }
                }
                if (!remainderIsZero) {
                    if (remainderStart[0] > '5') {
                        remainderIsGreater = 1;
                    } else if (remainderStart[0] < '5') {
                        remainderIsGreater = 0;
                    } else {
                        int laterNonzero = 0;
                        for (j = 1; j < drop; j++) {
                            if (remainderStart[j] != '0') {
                                laterNonzero = 1;
                                break;
                            }
                        }
                        if (laterNonzero)
                            remainderIsGreater = 1;
                        else
                            remainderIsTie = 1;
                    }
                }
                if (remainderIsZero) {
                    round_up = 0;
                } else {
                    switch (roundingMode) {
                    case NF_ROUNDINGMODE_CEIL:
                        round_up = isPositive;
                        break;
                    case NF_ROUNDINGMODE_FLOOR:
                        round_up = !isPositive;
                        break;
                    case NF_ROUNDINGMODE_EXPAND:
                        round_up = 1;
                        break;
                    case NF_ROUNDINGMODE_TRUNC:
                        round_up = 0;
                        break;
                    case NF_ROUNDINGMODE_HALFCEIL:
                        if (remainderIsGreater) round_up = 1;
                        else if (remainderIsTie) round_up = isPositive;
                        else round_up = 0;
                        break;
                    case NF_ROUNDINGMODE_HALFFLOOR:
                        if (remainderIsGreater) round_up = 1;
                        else if (remainderIsTie) round_up = !isPositive;
                        else round_up = 0;
                        break;
                    case NF_ROUNDINGMODE_HALFEXPAND:
                        if (remainderIsGreater || remainderIsTie) round_up = 1;
                        else round_up = 0;
                        break;
                    case NF_ROUNDINGMODE_HALFTRUNC:
                        if (remainderIsGreater) round_up = 1;
                        else round_up = 0;
                        break;
                    case NF_ROUNDINGMODE_HALFEVEN:
                        if (remainderIsGreater) {
                            round_up = 1;
                        } else if (remainderIsTie) {
                            int prefixOdd = 0;
                            if (prefix_len > 0)
                                prefixOdd = (scaledDigits[prefix_len - 1] - '0') & 1;
                            round_up = prefixOdd;
                        } else {
                            round_up = 0;
                        }
                        break;
                    default:
                        round_up = 0;
                    }
                }
                if (round_up) {
                    char *newDigits;
                    int j2;
                    if (prefix_len == 0) {
                        newDigits = (char*)jsMalloc(context, 2);
                        if (!newDigits) { jsFree(context, scaledDigits); return -1; }
                        newDigits[0] = '1';
                        newDigits[1] = '\0';
                    } else {
                        newDigits = (char*)jsMalloc(context, (size_t)prefix_len + 1);
                        if (!newDigits) { jsFree(context, scaledDigits); return -1; }
                        memcpy(newDigits, scaledDigits, (size_t)prefix_len);
                        newDigits[prefix_len] = '\0';
                        for (j2 = prefix_len - 1; j2 >= 0; j2--) {
                            if (newDigits[j2] == '9') {
                                newDigits[j2] = '0';
                            } else {
                                newDigits[j2]++;
                                break;
                            }
                        }
                        if (j2 < 0) {
                            jsFree(context, newDigits);
                            newDigits = (char*)jsMalloc(context, (size_t)prefix_len + 2);
                            if (!newDigits) { jsFree(context, scaledDigits); return -1; }
                            newDigits[0] = '1';
                            for (j2 = 0; j2 < prefix_len; j2++)
                                newDigits[j2 + 1] = '0';
                            newDigits[prefix_len + 1] = '\0';
                        }
                    }
                    jsFree(context, scaledDigits);
                    jsFree(context, mv->digits);
                    mv->digits = newDigits;
                    mv->num_digits = (int)strlen(newDigits);
                    mv->exponent = mv->exponent + drop;
                } else {
                    char *newDigits;
                    if (prefix_len == 0) {
                        newDigits = context->Strdup(CSTR("0"));
                    } else {
                        newDigits = (char*)jsMalloc(context, (size_t)prefix_len + 1);
                        if (!newDigits) { jsFree(context, scaledDigits); return -1; }
                        memcpy(newDigits, scaledDigits, (size_t)prefix_len);
                        newDigits[prefix_len] = '\0';
                    }
                    jsFree(context, scaledDigits);
                    jsFree(context, mv->digits);
                    mv->digits = newDigits;
                    mv->num_digits = (int)strlen(newDigits);
                    if (mv->num_digits == 1 && mv->digits[0] == '0')
                        mv->exponent = 0;
                    else
                        mv->exponent = mv->exponent + drop;
                }
            }
            bigDrop = 1;
            break;
        }
        M *= 10;
    }
    if (bigDrop)
        goto finalize;

    rem = intlMathValueModString(scaledDigits, scaledLength, M);

    if (rem == 0) {
        round_up = 0;
    } else {
        int isGreater, isTie;
        if (M % 2 == 1) {
            isTie = 0;
            isGreater = (rem > M / 2);
        } else {
            isTie = (rem == M / 2);
            isGreater = (rem > M / 2);
        }
        switch (roundingMode) {
        case NF_ROUNDINGMODE_CEIL:
            round_up = isPositive;
            break;
        case NF_ROUNDINGMODE_FLOOR:
            round_up = !isPositive;
            break;
        case NF_ROUNDINGMODE_EXPAND:
            round_up = 1;
            break;
        case NF_ROUNDINGMODE_TRUNC:
            round_up = 0;
            break;
        case NF_ROUNDINGMODE_HALFCEIL:
            if (isGreater) round_up = 1;
            else if (isTie) round_up = isPositive;
            else round_up = 0;
            break;
        case NF_ROUNDINGMODE_HALFFLOOR:
            if (isGreater) round_up = 1;
            else if (isTie) round_up = !isPositive;
            else round_up = 0;
            break;
        case NF_ROUNDINGMODE_HALFEXPAND:
            if (isGreater || isTie) round_up = 1;
            else round_up = 0;
            break;
        case NF_ROUNDINGMODE_HALFTRUNC:
            if (isGreater) round_up = 1;
            else round_up = 0;
            break;
        case NF_ROUNDINGMODE_HALFEVEN:
            if (isGreater) {
                round_up = 1;
            } else if (isTie) {
                int qParity = stringQuotientParity(scaledDigits, scaledLength, M);
                round_up = qParity;
            } else {
                round_up = 0;
            }
            break;
        default:
            round_up = 0;
        }
    }

    if (round_up) {
        addValue = M - rem;
        if (intlMathValueAddSmallInplace(scaledDigits, scaledLength, addValue) < 0) {
            jsFree(context, scaledDigits);
            scaledLength++;
            scaledDigits = (char*)jsMalloc(context, (size_t)scaledLength + 1);
            if (!scaledDigits) return -1;
            scaledDigits[0] = '1';
            for (i = 1; i < scaledLength; i++)
                scaledDigits[i] = '0';
            scaledDigits[scaledLength] = '\0';
        }
    } else {
        if (rem > 0) {
            if (intlMathValueSubtractSmallInplace(scaledDigits, scaledLength, rem) < 0) {
                jsFree(context, scaledDigits);
                return -1;
            }
        }
    }

    /* Strip leading zeros */
    i = 0;
    while (i < scaledLength && scaledDigits[i] == '0') i++;
    if (i == scaledLength) {
        jsFree(context, scaledDigits);
        jsFree(context, mv->digits);
        mv->digits = context->Strdup(CSTR("0"));
        mv->num_digits = 1;
        mv->exponent = 0;
        return 0;
    }
    if (i > 0) {
        memmove(scaledDigits, scaledDigits + i, (size_t)(scaledLength - i + 1));
        scaledLength -= i;
    }

    /* Drop the last 'drop' zeros */
    scaledLength -= drop;
    scaledLength = maximumInt(scaledLength, 0); /* XXX: fail safe */
    scaledDigits[scaledLength] = '\0';

    jsFree(context, mv->digits);
    mv->digits = scaledDigits;
    mv->num_digits = scaledLength;
    mv->exponent = mv->exponent + drop;

finalize:
    /* ToRawPrecision: a rounding carry may have added one extra digit. The
       extra digits are trailing zeros, drop them so that at most maxSD
       significant digits remain. */
    while (mv->num_digits > maxSD && mv->digits[mv->num_digits - 1] == '0') {
        mv->num_digits--;
        mv->digits[mv->num_digits] = '\0';
        mv->exponent++;
    }

    /* Pad to minimumSignificantDigits */
    if (mv->num_digits < minSD) {
        int pad = (int)(minSD - mv->num_digits);
        int new_len = mv->num_digits + pad;
        char *newDirect = (char*)jsMalloc(context, (size_t)new_len + 1);
        if (!newDirect) return -1;
        memcpy(newDirect, mv->digits, (size_t)mv->num_digits);
        for (i = 0; i < pad; i++)
            newDirect[mv->num_digits + i] = '0';
        newDirect[new_len] = '\0';
        jsFree(context, mv->digits);
        mv->digits = newDirect;
        mv->num_digits = new_len;
        mv->exponent -= pad;
    }

    return 0;
}

/* ---- data struct ---- */

typedef struct JSNumberFormatData {
    char *locale;
    char *localeCanonical;
    int numberingSystem;
    int has_numberingSystem_option;
    int style;
    char *currency;
    int currencyDisplay;
    int currencySign;
    char *unit;
    int unitDisplay;
    int minimumIntegerDigits;
    int minimumFractionDigits;
    int maximumFractionDigits;
    int minimumSignificantDigits;
    int maximumSignificantDigits;
    int hasMinimumSignificantDigits;
    int hasMaximumSignificantDigits;
    int useGrouping;
    int notation;
    int compactDisplay;      /* -1 = unset */
    int signDisplay;
    int roundingMode;
    int roundingPriority;
    int roundingIncrement;
    int trailingZeroDisplay;
} JSNumberFormatData;

static void jsNumberformatFinalizer(JSRuntime *runtime, JSValue value)
{
    JSNumberFormatData *s = (JSNumberFormatData*)JS_GetOpaque(value, jsNumberformatClassId);
    if (s) {
        runtime->Free(s->locale);
        runtime->Free(s->localeCanonical);
        runtime->Free(s->currency);
        runtime->Free(s->unit);
        runtime->Free(s);
    }
}

static JSClassDef jsNumberformatClass = {
    "NumberFormat",
    .finalizer = jsNumberformatFinalizer,
};

/* UnwrapNumberFormat: handle fallback symbol for cross-realm objects */
static JSValue jsNumberformatUnwrap(JSContext *context, JSValueConst thisValue)
{
    JSNumberFormatData *s;
    JSValue constructor, symbol, unwrapped;
    int isInstance;

    if (!JS_IsObject(thisValue))
        return context->ThrowTypeError("NumberFormat object expected");

    s = (JSNumberFormatData*)JS_GetOpaque(thisValue, jsNumberformatClassId);
    if (s)
        return context->DupValue(thisValue);

    /* No internal slot; check if it's an instance of NumberFormat */
    constructor = context->GetContextValue(JS_INTL_CTOR_NUMBERFORMAT);
    isInstance = context->OrdinaryIsInstanceOf(thisValue, constructor);
    context->FreeValue(constructor);
    if (isInstance < 0)
        return JS_EXCEPTION;
    if (!isInstance)
        return context->ThrowTypeError("NumberFormat object expected");

    /* Return the fallback symbol value */
    symbol = context->GetContextValue(JS_INTL_FALLBACK_SYMBOL);
    if (JS_IsException(symbol))
        return symbol;
    {
        JSAtom symbolAtom = context->ValueToAtom(symbol);
        unwrapped = context->GetProperty(thisValue, symbolAtom);
        context->FreeAtom(symbolAtom);
    }
    context->FreeValue(symbol);
    return unwrapped;
}

/* Helper: read number option with range validation */
JSValue jsNumberformatConstructor(JSContext *context,
                                            JSValueConst functionObject,
                                            JSValueConst thisValue,
                                            int argumentCount, JSValueConst *argumentValues,
                                            int flags)
{

    JSNumberFormatData *s;
    JSValue object = JS_UNDEFINED;
    JSValue options = JS_UNDEFINED;
    JSValueConst new_target;
    int isNew;

    isNew = (flags & JS_CALL_FLAG_CONSTRUCTOR) != 0;

    if (isNew) {
        new_target = thisValue;
    } else {
        /* Function call: implement ChainNumberFormat */
        new_target = functionObject;
    }

    s = (JSNumberFormatData*)jsMallocz(context, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;

    /* defaults */
    s->locale = context->Strdup(CSTR("en-US"));
    s->numberingSystem = NS_LATN;
    s->style = NF_STYLE_DECIMAL;
    s->currencyDisplay = NF_CURRENCYDISPLAY_SYMBOL;
    s->currencySign = NF_CURRENCYSIGN_STANDARD;
    s->unitDisplay = NF_UNITDISPLAY_SHORT;
    s->minimumIntegerDigits = 1;
    s->minimumFractionDigits = 0;
    s->maximumFractionDigits = 3;
    s->minimumSignificantDigits = 1;
    s->maximumSignificantDigits = 21;
    s->hasMinimumSignificantDigits = 0;
    s->hasMaximumSignificantDigits = 0;
    s->useGrouping = NF_GROUPING_AUTO;
    s->notation = NF_NOTATION_STANDARD;
    s->signDisplay = NF_SIGNDISPLAY_AUTO;
    s->roundingMode = NF_ROUNDINGMODE_HALFEXPAND;
    s->roundingPriority = NF_ROUNDINGPRIORITY_AUTO;
    s->roundingIncrement = 1;
    s->trailingZeroDisplay = NF_TRAILINGZERO_AUTO;
    s->compactDisplay = NF_COMPACT_UNSET;

    {
        char *canonical = NULL;
        if (js_canonicalizeLocaleList_first(context, argumentCount > 0 ? argumentValues[0] : JS_UNDEFINED, &canonical) < 0)
            goto fail;
        s->localeCanonical = canonical;
        if (canonical) {
            char *nanosecondsString = jsIntlLocaleGetNumberingSystem(context, canonical);
            if (nanosecondsString) {
                int ns = jsIntlStringToNumberingSystem(nanosecondsString);
                if (ns != NS_UNKNOWN)
                    s->numberingSystem = ns;
                jsFree(context, nanosecondsString);
            }
            {
                char *stripped = jsIntlStripUnicodeExtensions(context, canonical);
                if (stripped) {
                    jsFree(context, s->locale);
                    s->locale = stripped;
                }
            }
        }
    }

    /* parse options */
    if (argumentCount > 1 && !JS_IsUndefined(argumentValues[1])) {
        options = context->ToObject(argumentValues[1]);
        if (JS_IsException(options))
            goto fail;

        /* ResolveOptions reads: localeMatcher, numberingSystem */
        {
            int index = jsIntlGetStringOption(context, options, CSTR("localeMatcher"),
                                                 intl_localeMatcher_names,
                                                 countof(intl_localeMatcher_names),
                                                 INTL_LOCALEMATCHER_BESTFIT);
            if (index < 0)
                goto fail;
        }

        {
            JSValue nanosecondsValue = context->GetPropertyStr(options, CSTR("numberingSystem"));
            if (JS_IsException(nanosecondsValue))
                goto fail;
            if (!JS_IsUndefined(nanosecondsValue)) {
                const char *nanosecondsString = context->ToCString(nanosecondsValue);
                context->FreeValue(nanosecondsValue);
                if (nanosecondsString) {
                    int valid = 1;
                    int length = (int)strlen(nanosecondsString);
                    int i = 0;
                    if (length == 0) valid = 0;
                    while (i < length && valid) {
                        int seg_len = 0;
                        while (i < length && nanosecondsString[i] != '-') {
                            if (!isalnum((unsigned char)nanosecondsString[i])) {
                                valid = 0;
                                break;
                            }
                            seg_len++;
                            i++;
                        }
                        if (seg_len < 3 || seg_len > 8) valid = 0;
                        if (i < length && nanosecondsString[i] == '-') {
                            i++;
                            if (i >= length) valid = 0;
                        }
                    }
                    if (!valid) {
                        context->FreeCString(nanosecondsString);
                        context->ThrowRangeError("invalid numberingSystem option");
                        goto fail;
                    }
                    {
                        int ns = jsIntlStringToNumberingSystem(nanosecondsString);
                        if (ns != NS_UNKNOWN) {
                            s->has_numberingSystem_option = 1;
                            s->numberingSystem = ns;
                        }
                    }
                    context->FreeCString(nanosecondsString);
                }
            }
        }

        /* SetNumberFormatUnitOptions order: style, currency, currencyDisplay, currencySign, unit, unitDisplay */
        {
            int index = jsIntlGetStringOption(context, options, CSTR("style"),
                                                 numberFormatStyleNames,
                                                 countof(numberFormatStyleNames),
                                                 NF_STYLE_DECIMAL);
            if (index < 0)
                goto fail;
            s->style = index;
        }

        {
            JSValue currencyValue = context->GetPropertyStr(options, CSTR("currency"));
            if (JS_IsException(currencyValue))
                goto fail;
            if (!JS_IsUndefined(currencyValue)) {
                size_t slen;
                const char *currencyString = context->ToCStringLen(&slen, currencyValue);
                context->FreeValue(currencyValue);
                if (currencyString) {
                    if (slen == 3 && strlen(currencyString) == slen &&
                        isalpha((unsigned char)currencyString[0]) &&
                        isalpha((unsigned char)currencyString[1]) &&
                        isalpha((unsigned char)currencyString[2])) {
                        char upperCurrency[4];
                        upperCurrency[0] = (char)toupper((unsigned char)currencyString[0]);
                        upperCurrency[1] = (char)toupper((unsigned char)currencyString[1]);
                        upperCurrency[2] = (char)toupper((unsigned char)currencyString[2]);
                        upperCurrency[3] = '\0';
                        jsFree(context, s->currency);
                        s->currency = context->Strdup(CString::FromNul(upperCurrency, CSTRING_MAX_LEN));
                        context->FreeCString(currencyString);
                    } else {
                        context->FreeCString(currencyString);
                        context->ThrowRangeError("invalid currency code");
                        goto fail;
                    }
                }
            }
        }

        {
            int index = jsIntlGetStringOption(context, options, CSTR("currencyDisplay"),
                                                 numberFormatCurrencydisplayNames,
                                                 countof(numberFormatCurrencydisplayNames),
                                                 NF_CURRENCYDISPLAY_SYMBOL);
            if (index < 0)
                goto fail;
            s->currencyDisplay = index;
        }

        {
            int index = jsIntlGetStringOption(context, options, CSTR("currencySign"),
                                                 numberFormatCurrencysignNames,
                                                 countof(numberFormatCurrencysignNames),
                                                 NF_CURRENCYSIGN_STANDARD);
            if (index < 0)
                goto fail;
            s->currencySign = index;
        }

        /* Validate currency is present when style is currency */
        if (s->style == NF_STYLE_CURRENCY && !s->currency) {
            context->ThrowTypeError("currency option is required when style is currency");
            goto fail;
        }

        /* Only store currency when style is currency */
        if (s->style != NF_STYLE_CURRENCY) {
            jsFree(context, s->currency);
            s->currency = NULL;
        }

        {
            JSValue unitValue = context->GetPropertyStr(options, CSTR("unit"));
            if (JS_IsException(unitValue))
                goto fail;
            if (!JS_IsUndefined(unitValue)) {
                const char *unitString = context->ToCString(unitValue);
                context->FreeValue(unitValue);
                if (unitString) {
                    jsFree(context, s->unit);
                    s->unit = context->Strdup(CString::FromNul(unitString, CSTRING_MAX_LEN));
                    context->FreeCString(unitString);
                }
            }
        }

        /* Validate unit is present when style is unit, and well-formed */
        if (s->style == NF_STYLE_UNIT && !s->unit) {
            context->ThrowTypeError("unit option is required when style is unit");
            goto fail;
        }
        if (s->unit && !isWellFormedUnitIdentifier(s->unit)) {
            context->ThrowRangeError("invalid unit identifier");
            goto fail;
        }

        {
            int index = jsIntlGetStringOption(context, options, CSTR("unitDisplay"),
                                                 numberFormatUnitdisplayNames,
                                                 countof(numberFormatUnitdisplayNames),
                                                 NF_UNITDISPLAY_SHORT);
            if (index < 0)
                goto fail;
            s->unitDisplay = index;
        }

        /* notation */
        {
            int index = jsIntlGetStringOption(context, options, CSTR("notation"),
                                                 numberFormatNotationNames,
                                                 countof(numberFormatNotationNames),
                                                 NF_NOTATION_STANDARD);
            if (index < 0)
                goto fail;
            s->notation = index;
        }

        /* Default fraction digits for currency and percent styles */
        int defaultMnfd = s->minimumFractionDigits;
        int defaultMxfd = s->maximumFractionDigits;

        if (s->style == NF_STYLE_CURRENCY && s->currency) {
            if (s->notation == NF_NOTATION_STANDARD) {
                int digits = jsIntlGetCurrencyDigits(s->currency);
                defaultMnfd = digits;
                defaultMxfd = digits;
            } else {
                defaultMnfd = 0;
                if (s->notation == NF_NOTATION_COMPACT)
                    defaultMxfd = 0;
                else
                    defaultMxfd = 3;
            }
        } else if (s->style == NF_STYLE_PERCENT) {
            defaultMnfd = 0;
            defaultMxfd = 0;
        }

        s->minimumFractionDigits = defaultMnfd;
        s->maximumFractionDigits = defaultMxfd;

        /* SetNumberFormatDigitOptions order: mnid, mnfd, mxfd, mnsd, mxsd, roundingIncrement, roundingMode, roundingPriority, trailingZeroDisplay */
        {
            int v, returnValue;
            int hasMnfd = 0, hasMxfd = 0;
            returnValue = jsIntlGetNumberOption(context, options, CSTR("minimumIntegerDigits"), &v, 1, 21);
            if (returnValue < 0) goto fail;
            if (returnValue > 0) s->minimumIntegerDigits = v;

            returnValue = jsIntlGetNumberOption(context, options, CSTR("minimumFractionDigits"), &v, 0, 100);
            if (returnValue < 0) goto fail;
            if (returnValue > 0) {
                s->minimumFractionDigits = v;
                hasMnfd = 1;
            }

            returnValue = jsIntlGetNumberOption(context, options, CSTR("maximumFractionDigits"), &v, 0, 100);
            if (returnValue < 0) goto fail;
            if (returnValue > 0) {
                s->maximumFractionDigits = v;
                hasMxfd = 1;
            }

            /* Apply spec adjustment when only one of mnfd/mxfd is provided */
            if (hasMxfd && !hasMnfd) {
                s->minimumFractionDigits = s->maximumFractionDigits < defaultMnfd ? s->maximumFractionDigits : defaultMnfd;
            } else if (hasMnfd && !hasMxfd) {
                s->maximumFractionDigits = s->minimumFractionDigits > defaultMxfd ? s->minimumFractionDigits : defaultMxfd;
            }

            returnValue = jsIntlGetNumberOption(context, options, CSTR("minimumSignificantDigits"), &v, 1, 21);
            if (returnValue < 0) goto fail;
            if (returnValue > 0) {
                s->minimumSignificantDigits = v;
                s->hasMinimumSignificantDigits = 1;
            }

            returnValue = jsIntlGetNumberOption(context, options, CSTR("maximumSignificantDigits"), &v, 1, 21);
            if (returnValue < 0) goto fail;
            if (returnValue > 0) {
                s->maximumSignificantDigits = v;
                s->hasMaximumSignificantDigits = 1;
            }

            /* If either significant digits option is set, apply defaults and validate */
            if (s->hasMinimumSignificantDigits || s->hasMaximumSignificantDigits) {
                int mnsd = s->hasMinimumSignificantDigits ? s->minimumSignificantDigits : 1;
                int mxsd = s->hasMaximumSignificantDigits ? s->maximumSignificantDigits : 21;
                if (mxsd < mnsd) {
                    context->ThrowRangeError("maximumSignificantDigits must be >= minimumSignificantDigits");
                    goto fail;
                }
                s->minimumSignificantDigits = mnsd;
                s->maximumSignificantDigits = mxsd;
            }

            returnValue = jsIntlGetNumberOption(context, options, CSTR("roundingIncrement"), &v, 1, 5000);
            if (returnValue < 0) goto fail;
            if (returnValue > 0) {
                static const int validIncrements[] = {1, 2, 5, 10, 20, 25, 50, 100, 200, 250, 500, 1000, 2000, 2500, 5000};
                int valid = 0;
                int j;
                for (j = 0; j < 15; j++) {
                    if (validIncrements[j] == v) {
                        valid = 1;
                        break;
                    }
                }
                if (!valid) {
                    context->ThrowRangeError("roundingIncrement out of range");
                    goto fail;
                }
                s->roundingIncrement = v;
            }

            returnValue = jsIntlGetStringOption(context, options, CSTR("roundingMode"),
                                            numberFormatRoundingmodeNames,
                                            countof(numberFormatRoundingmodeNames),
                                            NF_ROUNDINGMODE_HALFEXPAND);
            if (returnValue < 0) goto fail;
            s->roundingMode = returnValue;

            returnValue = jsIntlGetStringOption(context, options, CSTR("roundingPriority"),
                                            numberFormatRoundingpriorityNames,
                                            countof(numberFormatRoundingpriorityNames),
                                            NF_ROUNDINGPRIORITY_AUTO);
            if (returnValue < 0) goto fail;
            s->roundingPriority = returnValue;

            /* Validate roundingIncrement constraints */
            if (s->roundingIncrement > 1) {
                if (s->roundingPriority != NF_ROUNDINGPRIORITY_AUTO) {
                    context->ThrowTypeError("roundingIncrement cannot be used with morePrecision or lessPrecision");
                    goto fail;
                }
                if (s->hasMinimumSignificantDigits || s->hasMaximumSignificantDigits) {
                    context->ThrowTypeError("roundingIncrement cannot be used with significant digits");
                    goto fail;
                }
                if (s->maximumFractionDigits != s->minimumFractionDigits) {
                    context->ThrowRangeError("maximumFractionDigits must equal minimumFractionDigits when roundingIncrement is used");
                    goto fail;
                }
            }

            returnValue = jsIntlGetStringOption(context, options, CSTR("trailingZeroDisplay"),
                                            numberFormatTrailingzeroNames,
                                            countof(numberFormatTrailingzeroNames),
                                            NF_TRAILINGZERO_AUTO);
            if (returnValue < 0) goto fail;
            s->trailingZeroDisplay = returnValue;

            /* Compact notation default digit options per SetNumberFormatDigitOptions */
            if (s->notation == NF_NOTATION_COMPACT &&
                s->roundingPriority == NF_ROUNDINGPRIORITY_AUTO &&
                !s->hasMinimumSignificantDigits && !s->hasMaximumSignificantDigits &&
                !hasMnfd && !hasMxfd) {
                s->minimumFractionDigits = 0;
                s->maximumFractionDigits = 0;
                s->minimumSignificantDigits = 1;
                s->maximumSignificantDigits = 2;
                s->roundingPriority = NF_ROUNDINGPRIORITY_MOREPRECISION;
            }
        }

        /* Back to constructor: compactDisplay, useGrouping, signDisplay */
        {
            int index = jsIntlGetStringOption(context, options, CSTR("compactDisplay"),
                                                 numberFormatCompactNames,
                                                 countof(numberFormatCompactNames),
                                                 NF_COMPACT_UNSET);
            if (index < 0)
                goto fail;
            s->compactDisplay = index;
        }

        /* useGrouping: GetBooleanOrStringNumberFormatOption */
        {
            static const CString ugStringValues[] = {CSTR("min2"), CSTR("auto"), CSTR("always"), CSTR("true"), CSTR("false")};
            JSValue v = context->GetPropertyStr(options, CSTR("useGrouping"));
            if (JS_IsException(v))
                goto fail;
            if (JS_IsUndefined(v)) {
                context->FreeValue(v);
                s->useGrouping = (s->notation == NF_NOTATION_COMPACT) ? NF_GROUPING_MIN2 : NF_GROUPING_AUTO;
            } else if (JS_IsBool(v) && context->ToBool(v)) {
                context->FreeValue(v);
                s->useGrouping = NF_GROUPING_ALWAYS;
            } else if (context->ToBool(v) == 0) {
                context->FreeValue(v);
                s->useGrouping = NF_GROUPING_FALSE_BOOL;
            } else {
                {
                    int i, found = 0;
                    const char *str = context->ToCString(v);
                    context->FreeValue(v);
                    if (!str)
                        goto fail;
                    for (i = 0; i < 5; i++) {
                        if (ugStringValues[i].EqualsNul(str)) {
                            found = 1;
                            break;
                        }
                    }
                    context->FreeCString(str);
                    if (!found) {
                        context->ThrowRangeError("invalid useGrouping option");
                        goto fail;
                    }
                    if (i == 3 || i == 4) { /* "true" or "false" -> fallback */
                        s->useGrouping = (s->notation == NF_NOTATION_COMPACT) ? NF_GROUPING_MIN2 : NF_GROUPING_AUTO;
                    } else if (i == 0) {
                        s->useGrouping = NF_GROUPING_MIN2;
                    } else if (i == 1) {
                        s->useGrouping = NF_GROUPING_AUTO;
                    } else {
                        s->useGrouping = NF_GROUPING_ALWAYS;
                    }
                }
            }
        }

        {
            int index = jsIntlGetStringOption(context, options, CSTR("signDisplay"),
                                                 numberFormatSigndisplayNames,
                                                 countof(numberFormatSigndisplayNames),
                                                 NF_SIGNDISPLAY_AUTO);
            if (index < 0)
                goto fail;
            s->signDisplay = index;
        }

        context->FreeValue(options);
        options = JS_UNDEFINED;
    }

    /* compactDisplay defaults to "short" when notation is compact */
    if (s->notation == NF_NOTATION_COMPACT && s->compactDisplay == NF_COMPACT_UNSET)
        s->compactDisplay = NF_COMPACT_SHORT;

    /* currency style must have currency option */
    if (s->style == NF_STYLE_CURRENCY && !s->currency) {
        context->ThrowTypeError("currency code is required with currency style");
        goto fail;
    }

    /* Rebuild locale with preserved Unicode extensions */
    if (s->localeCanonical) {
        int preserveNu = 0;

        if (jsIntlLocaleHasKey(s->localeCanonical, "nu")) {
            char *extensionValue = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "nu");
            if (extensionValue) {
                int extensionNanoseconds = jsIntlStringToNumberingSystem(extensionValue);
                if (!s->has_numberingSystem_option || extensionNanoseconds == s->numberingSystem)
                    preserveNu = 1;
                jsFree(context, extensionValue);
            }
        }

        if (preserveNu) {
            DynBuf db;
            jsIntlDynamicBufferInitialize(context, &db);
            dynamicBufferPutstr(&db, s->locale);
            dynamicBufferPut(&db, (uint8_t *)"-u", (size_t)2);
            {
                char *v = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "nu");
                if (v) {
                    dynamicBufferPut(&db, (uint8_t *)"-nu-", (size_t)4);
                    dynamicBufferPutstr(&db, v);
                    jsFree(context, v);
                }
            }
            dynamicBufferPut(&db, (uint8_t *)"", (size_t)1);
            if (dynamicBufferError(&db)) {
                dynamicBufferFree(&db);
                return JS_EXCEPTION;
            }
            jsFree(context, s->locale);
            s->locale = context->Strdup(CString::FromNul((char *)db.buffer, CSTRING_MAX_LEN));
            dynamicBufferFree(&db);
        }
    }

    object = context->CreateFromConstructor(new_target, jsNumberformatClassId);
    if (JS_IsException(object))
        goto fail;
    JS_SetOpaque(object, s);

    if (!isNew) {
        /* ChainNumberFormat: if this is a NumberFormat instance, define fallback symbol */
        JSValue constructor = context->GetContextValue(JS_INTL_CTOR_NUMBERFORMAT);
        int isInstance = context->OrdinaryIsInstanceOf(thisValue, constructor);
        context->FreeValue(constructor);
        if (isInstance < 0) {
            context->FreeValue(object);
            return JS_EXCEPTION;
        }
        if (isInstance) {
            JSValue symbol = context->GetContextValue(JS_INTL_FALLBACK_SYMBOL);
            if (JS_IsException(symbol)) {
                context->FreeValue(object);
                return JS_EXCEPTION;
            }
            if (!JS_IsUndefined(symbol)) {
                JSAtom symbolAtom = context->ValueToAtom(symbol);
                context->DefinePropertyValue(thisValue, symbolAtom, context->DupValue(object), 0);
                context->FreeAtom(symbolAtom);
            }
            context->FreeValue(symbol);
            context->FreeValue(object);
            return context->DupValue(thisValue);
        }
    }
    return object;
 fail:
    context->FreeValue(options);
    if (s->locale) jsFree(context, s->locale);
    if (s->localeCanonical) jsFree(context, s->localeCanonical);
    if (s->currency) jsFree(context, s->currency);
    if (s->unit) jsFree(context, s->unit);
    jsFree(context, s);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

/* Helper: format integer part with grouping */

typedef struct {
    const char *localePrefix;
    const char *unit;
    const char *shortPattern;
    const char *shortSingular;
    const char *narrowPattern;
    const char *narrowSingular;
    const char *longPattern;
    const char *longSingular;
} UnitPatternEntry;

static const UnitPatternEntry unitPatterns[] = {
    {"en", "percent", "{number}%", NULL, "{number}%", NULL, "{number} percent", NULL},
    {"en", "kilometer-per-hour", "{number} km/h", NULL, "{number}km/h", NULL, "{number} kilometers per hour", NULL},
    {"en", "day", "{number} days", "{number} day", "{number}d", NULL, "{number} days", "{number} day"},
    {"en", "hour", "{number} hr", NULL, "{number}h", NULL, "{number} hours", "{number} hour"},
    {"en", "minute", "{number} min", NULL, "{number}m", NULL, "{number} minutes", "{number} minute"},
    {"en", "second", "{number} sec", NULL, "{number}s", NULL, "{number} seconds", "{number} second"},
    {"en", "week", "{number} wks", "{number} wk", "{number}w", NULL, "{number} weeks", "{number} week"},
    {"en", "month", "{number} mths", "{number} mth", "{number}m", NULL, "{number} months", "{number} month"},
    {"en", "year", "{number} yrs", "{number} yr", "{number}y", NULL, "{number} years", "{number} year"},
    {"en-GB", "hour", "{number} hr", NULL, "{number}h", NULL, "{number} hours", "{number} hour"},
    {"en-GB", "minute", "{number} mins", "{number} min", "{number}m", NULL, "{number} minutes", "{number} minute"},
    {"en-GB", "second", "{number} secs", "{number} sec", "{number}s", NULL, "{number} seconds", "{number} second"},
    {"de", "kilometer-per-hour", "{number} km/h", NULL, "{number} km/h", NULL, "{number} Kilometer pro Stunde", NULL},
    {"de", "hour", "{number} Std.", NULL, "{number}h", NULL, "{number} Stunden", "{number} Stunde"},
    {"de", "minute", "{number} Min.", NULL, "{number} Min.", NULL, "{number} Minuten", "{number} Minute"},
    {"de", "second", "{number} Sek.", NULL, "{number} Sek.", NULL, "{number} Sekunden", "{number} Sekunde"},
    {"ja", "kilometer-per-hour", "{number} km/h", NULL, "{number}km/h", NULL, "時速 {number} キロメートル", NULL},
    {"ja", "hour", "{number} 時間", NULL, "{number}h", NULL, "{number} 時間", NULL},
    {"ja", "minute", "{number} 分", NULL, "{number}m", NULL, "{number} 分", NULL},
    {"ja", "second", "{number} 秒", NULL, "{number}s", NULL, "{number} 秒", NULL},
    {"ko", "kilometer-per-hour", "{number}km/h", NULL, "{number}km/h", NULL, "시속 {number}킬로미터", NULL},
    {"zh", "kilometer-per-hour", "{number} 公里/小時", NULL, "{number}公里/小時", NULL, "每小時 {number} 公里", NULL},
    {"zh", "hour", "{number}小时", NULL, "{number}h", NULL, "{number}小时", NULL},
    {"zh", "minute", "{number}分钟", NULL, "{number}m", NULL, "{number}分钟", NULL},
    {"zh", "second", "{number}秒", NULL, "{number}s", NULL, "{number}秒", NULL},
    {"zh-Hant", "hour", "{number} 小時", NULL, "{number}h", NULL, "{number} 小時", NULL},
    {"zh-Hant", "minute", "{number} 分鐘", NULL, "{number}m", NULL, "{number} 分鐘", NULL},
    {"zh-Hant", "second", "{number} 秒", NULL, "{number}s", NULL, "{number} 秒", NULL},
};

static int unitValueIsOne(const IntlMV *mv)
{
    int i;
    if (mv->num_digits == 0)
        return 0;
    if (mv->digits[0] != '1')
        return 0;
    for (i = 1; i < mv->num_digits; i++) {
        if (mv->digits[i] != '0')
            return 0;
    }
    return mv->exponent + mv->num_digits - 1 == 0;
}

static const char *getUnitPattern(const UnitPatternEntry *e, int unitDisplay, int is_one)
{
    const char *pat;
    if (unitDisplay == NF_UNITDISPLAY_NARROW) {
        pat = is_one && e->narrowSingular ? e->narrowSingular : e->narrowPattern;
    } else if (unitDisplay == NF_UNITDISPLAY_LONG) {
        pat = is_one && e->longSingular ? e->longSingular : e->longPattern;
    } else {
        pat = is_one && e->shortSingular ? e->shortSingular : e->shortPattern;
    }
    return pat;
}

static const UnitPatternEntry *findUnitPattern(const char *locale, const char *unit)
{
    int i;
    int localeLength = (int)strlen(locale);
    /* First pass: exact match */
    for (i = 0; i < (int)countof(unitPatterns); i++) {
        const UnitPatternEntry *e = &unitPatterns[i];
        if (!strcmp(locale, e->localePrefix) && !strcmp(unit, e->unit))
            return e;
    }
    /* Second pass: prefix match (only if remainder is '\0' or '-') */
    for (i = 0; i < (int)countof(unitPatterns); i++) {
        const UnitPatternEntry *e = &unitPatterns[i];
        int prefix_len = (int)strlen(e->localePrefix);
        if (localeLength >= prefix_len && !memcmp(locale, e->localePrefix, (size_t)prefix_len) &&
            !strcmp(unit, e->unit)) {
            char next = locale[prefix_len];
            if (next == '\0' || next == '-')
                return e;
        }
    }
    return NULL;
}

static JSValue numberFormatFinishWithDigits(JSContext *context, DynBuf *db, int numberingSystem)
{
    char *newBuffer;
    int i, j;
    int length;
    JSValue returnValue;

    if (dynamicBufferError(db)) {
        dynamicBufferFree(db);
        return JS_EXCEPTION;
    }

    if (numberingSystem == NS_LATN) {
        returnValue = context->NewString(CString::FromNul((const char *)db->buffer, db->size));
        dynamicBufferFree(db);
        return returnValue;
    }

    length = (int)db->size - 1; /* exclude '\0' */
    newBuffer = (char*)jsMalloc(context, (size_t)(length * 4 + 1));
    if (!newBuffer) {
        dynamicBufferFree(db);
        return JS_EXCEPTION;
    }

    j = 0;
    for (i = 0; i < length; i++) {
        unsigned char c = db->buffer[i];
        if (c >= '0' && c <= '9') {
            uint32_t cp = numberFormatGetDigit(numberingSystem, c - '0');
            if (cp != 0) {
                j += unicodeToUtf8((uint8_t *)newBuffer + j, cp);
            } else {
                newBuffer[j++] = (char)c;
            }
        } else {
            newBuffer[j++] = (char)c;
        }
    }
    newBuffer[j] = '\0';
    dynamicBufferFree(db);
    returnValue = context->NewString(CString::FromNul(newBuffer, CSTRING_MAX_LEN));
    jsFree(context, newBuffer);
    return returnValue;
}

static void addGrouping(DynBuf *db, const char *digits, int length, const char *groupSep, int min2,
                         int groupSize1, int groupSize2)
{
    int firstGroup;
    int i;
    int remaining = length;
    int groups[20];
    int numberGroups = 0;
    int gi;

    /* Determine group boundaries from right to left */
    if (remaining > 0) {
        int gs1 = groupSize1 > 0 ? groupSize1 : 3;
        int gs2 = groupSize2 > 0 ? groupSize2 : gs1;
        int first = remaining > gs1 ? gs1 : remaining;
        groups[numberGroups++] = first;
        remaining -= first;
        while (remaining > 0) {
            int g = remaining > gs2 ? gs2 : remaining;
            if (numberGroups >= countof(groups))
                break; /* XXX: return an error or dynamic groups alloc ? */
            groups[numberGroups++] = g;
            remaining -= g;
        }
    }

    if (numberGroups == 0) {
        dynamicBufferPut(db, (const uint8_t *)digits, (size_t)length);
        return;
    }

    /* The most significant group is at the end of groups[] */
    firstGroup = groups[numberGroups - 1];

    if (min2 && numberGroups == 2 && firstGroup < 2) {
        /* min2: don't group if there are exactly 2 groups and the most significant group has < 2 digits */
        dynamicBufferPut(db, (const uint8_t *)digits, (size_t)length);
        return;
    }

    /* Output groups from left to right */
    i = 0;
    for (gi = numberGroups - 1; gi >= 0; gi--) {
        if (gi < numberGroups - 1)
            dynamicBufferPutstr(db, groupSep);
        dynamicBufferPut(db, (const uint8_t *)digits + i, (size_t)groups[gi]);
        i += groups[gi];
    }
}

static void numberFormatAddPart(JSContext *context, JSValue parts, CString type, CString value)
{
    JSValue part;
    int32_t length = 0;
    JSValue lv;

    if (JS_IsUndefined(parts))
        return;

    part = context->NewObject();
    if (JS_IsException(part))
        return;
    context->SetPropertyStr(part, CSTR("type"), context->NewString(type));
    context->SetPropertyStr(part, CSTR("value"), context->NewString(value));

    lv = context->GetPropertyStr(parts, CSTR("length"));
    if (!JS_IsException(lv)) {
        context->ToInt32(&length, lv);
        context->FreeValue(lv);
    }
    context->DefinePropertyValueUint32(parts, (uint32_t)length, part, JS_PROP_C_W_E);
}

static void numberFormatAddGroupedIntegerParts(JSContext *context, JSValue parts, const char *digits, int length,
                                          const char *groupSep, int min2,
                                          int groupSize1, int groupSize2)
{
    int remaining = length;
    int groups[20];
    int numberGroups = 0;
    int gi;
    int firstGroup;
    char *temporary;
    int i;

    if (remaining > 0) {
        int gs1 = groupSize1 > 0 ? groupSize1 : 3;
        int gs2 = groupSize2 > 0 ? groupSize2 : gs1;
        int first = remaining > gs1 ? gs1 : remaining;
        groups[numberGroups++] = first;
        remaining -= first;
        while (remaining > 0) {
            int g = remaining > gs2 ? gs2 : remaining;
            if (numberGroups >= countof(groups))
                break; /* XXX: return an error or dynamic groups alloc ? */
            groups[numberGroups++] = g;
            remaining -= g;
        }
    }

    if (numberGroups == 0) {
        temporary = (char*)jsMalloc(context, (size_t)length + 1);
        if (!temporary) return;
        memcpy(temporary, digits, (size_t)length);
        temporary[length] = '\0';
        numberFormatAddPart(context, parts, CSTR("integer"), CString::FromNul(temporary, CSTRING_MAX_LEN));
        jsFree(context, temporary);
        return;
    }

    firstGroup = groups[numberGroups - 1];

    if (min2 && numberGroups == 2 && firstGroup < 2) {
        temporary = (char*)jsMalloc(context, (size_t)length + 1);
        if (!temporary) return;
        memcpy(temporary, digits, (size_t)length);
        temporary[length] = '\0';
        numberFormatAddPart(context, parts, CSTR("integer"), CString::FromNul(temporary, CSTRING_MAX_LEN));
        jsFree(context, temporary);
        return;
    }

    i = 0;
    for (gi = numberGroups - 1; gi >= 0; gi--) {
        if (gi < numberGroups - 1)
            numberFormatAddPart(context, parts, CSTR("group"), CString::FromNul(groupSep, CSTRING_MAX_LEN));
        temporary = (char*)jsMalloc(context, (size_t)(groups[gi] + 1));
        if (!temporary) continue;
        memcpy(temporary, digits + i, (size_t)groups[gi]);
        temporary[groups[gi]] = '\0';
        numberFormatAddPart(context, parts, CSTR("integer"), CString::FromNul(temporary, CSTRING_MAX_LEN));
        jsFree(context, temporary);
        i += groups[gi];
    }
}

static JSValue intlMathValueFormatStandard(JSContext *context, IntlMV *mv, JSNumberFormatData *s,
                                        const LocaleData *ldata, int stripTrailingZeros,
                                        JSValue parts)
{
    DynBuf db;
    JSValue returnValue;
    const char *pattern;
    int is_negative = mv->sign;
    int is_zero = (mv->num_digits == 1 && mv->digits[0] == '0');
    char *intString = NULL;
    char *fracString = NULL;
    int intLength = 0;
    int fracLength = 0;
    int i;
    int signatureDigits;

    jsIntlDynamicBufferInitialize(context, &db);

    signatureDigits = (s->roundingPriority == NF_ROUNDINGPRIORITY_AUTO &&
                  (s->hasMinimumSignificantDigits || s->hasMaximumSignificantDigits));

    /* Build integer and fraction strings */
    if (mv->exponent >= 0) {
        /* Pure integer: digits followed by exponent zeros */
        intLength = mv->num_digits + mv->exponent;
        intString = (char*)jsMalloc(context, (size_t)intLength + 1);
        if (!intString) goto fail;
        memcpy(intString, mv->digits, (size_t)mv->num_digits);
        for (i = 0; i < mv->exponent; i++)
            intString[mv->num_digits + i] = '0';
        intString[intLength] = '\0';
        fracLength = 0;
    } else {
        int int_part = mv->num_digits + mv->exponent; /* may be <= 0 */
        if (int_part > 0) {
            intLength = int_part;
            intString = (char*)jsMalloc(context, (size_t)intLength + 1);
            if (!intString) goto fail;
            memcpy(intString, mv->digits, (size_t)intLength);
            intString[intLength] = '\0';
            fracLength = -mv->exponent;
            fracString = (char*)jsMalloc(context, (size_t)fracLength + 1);
            if (!fracString) goto fail;
            memcpy(fracString, mv->digits + int_part, (size_t)fracLength);
            fracString[fracLength] = '\0';
        } else if (int_part == 0) {
            intLength = 1;
            intString = context->Strdup(CSTR("0"));
            if (!intString) goto fail;
            fracLength = mv->num_digits;
            fracString = (char*)jsMalloc(context, (size_t)fracLength + 1);
            if (!fracString) goto fail;
            memcpy(fracString, mv->digits, (size_t)fracLength);
            fracString[fracLength] = '\0';
        } else {
            /* int_part < 0: leading zeros in fraction */
            int leadingZeros = (int)(-mv->exponent - mv->num_digits);
            intLength = 1;
            intString = context->Strdup(CSTR("0"));
            if (!intString) goto fail;
            fracLength = -mv->exponent;
            fracString = (char*)jsMalloc(context, (size_t)fracLength + 1);
            if (!fracString) goto fail;
            for (i = 0; i < leadingZeros; i++)
                fracString[i] = '0';
            memcpy(fracString + leadingZeros, mv->digits, (size_t)mv->num_digits);
            fracString[fracLength] = '\0';
        }
    }

    /* ToRawPrecision step 7: remove the trailing zeros of the fraction which
       are not needed to satisfy minimumSignificantDigits */
    if (fracLength > 0 && signatureDigits) {
        int allowed = mv->num_digits - s->minimumSignificantDigits;
        if (allowed < 0)
            allowed = 0;
        while (allowed > 0 && fracString[fracLength - 1] == '0') {
            fracLength--;
            allowed--;
        }
        if (fracLength == 0) {
            jsFree(context, fracString);
            fracString = NULL;
        } else {
            fracString[fracLength] = '\0';
        }
    }

    /* Strip trailing zeros down to minimumFractionDigits */
    if (fracLength > 0 && stripTrailingZeros) {
        while (fracLength > s->minimumFractionDigits && fracString[fracLength - 1] == '0')
            fracLength--;
        if (fracLength == 0) {
            jsFree(context, fracString);
            fracString = NULL;
        } else {
            fracString[fracLength] = '\0';
        }
    }

    /* Pad integer part to minimumIntegerDigits */
    if (intLength < s->minimumIntegerDigits) {
        int pad = (int)(s->minimumIntegerDigits - intLength);
        char *padded = (char*)jsMalloc(context, (size_t)(s->minimumIntegerDigits + 1));
        if (!padded) goto fail;
        memset(padded, '0', (size_t)pad);
        memcpy(padded + pad, intString, (size_t)intLength);
        padded[s->minimumIntegerDigits] = '\0';
        jsFree(context, intString);
        intString = padded;
        intLength = s->minimumIntegerDigits;
    }

    /* Select pattern based on signDisplay */
    {
        int useNegativePattern = 0;
        int prependPlus = 0;
        if (s->signDisplay == NF_SIGNDISPLAY_NEVER) {
            useNegativePattern = 0;
        } else if (s->signDisplay == NF_SIGNDISPLAY_NEGATIVE) {
            useNegativePattern = is_negative && !is_zero;
        } else if (s->signDisplay == NF_SIGNDISPLAY_EXCEPTZERO) {
            useNegativePattern = is_negative && !is_zero;
            prependPlus = !is_negative && !is_zero;
        } else if (s->signDisplay == NF_SIGNDISPLAY_ALWAYS) {
            useNegativePattern = is_negative;
            prependPlus = !is_negative;
        } else {
            /* auto */
            useNegativePattern = is_negative;
        }
        if (prependPlus) {
            dynamicBufferPutstr(&db, NS_PLUS(ldata->symbols));
            if (!JS_IsUndefined(parts))
                numberFormatAddPart(context, parts, CSTR("plusSign"), CString::FromNul(NS_PLUS(ldata->symbols), CSTRING_MAX_LEN));
        }
        if (s->style == NF_STYLE_PERCENT) {
            pattern = useNegativePattern ? NP_PCT_NEG(ldata->patterns) : NP_PCT_POS(ldata->patterns);
        } else if (s->style == NF_STYLE_CURRENCY) {
            if (s->currencySign == NF_CURRENCYSIGN_ACCOUNTING) {
                pattern = useNegativePattern ? NP_ACC_NEG(ldata->patterns) : NP_ACC_POS(ldata->patterns);
            } else {
                pattern = useNegativePattern ? NP_CUR_NEG(ldata->patterns) : NP_CUR_POS(ldata->patterns);
            }
        } else {
            pattern = useNegativePattern ? NP_DEC_NEG(ldata->patterns) : NP_DEC_POS(ldata->patterns);
        }
    }

    /* Build grouped integer string */
    {
        char *ungroupedIntString = intString;
        int ungroupedIntLength = intLength;
        DynBuf groupDb;
        jsIntlDynamicBufferInitialize(context, &groupDb);
        if (s->useGrouping != NF_GROUPING_FALSE_BOOL) {
            int min2 = (s->useGrouping == NF_GROUPING_MIN2);
            addGrouping(&groupDb, intString, intLength, NS_GROUP(ldata->symbols), min2,
                         ldata->groupSize1, ldata->groupSize2);
        } else {
            dynamicBufferPutstr(&groupDb, intString);
        }
        dynamicBufferPutc(&groupDb, '\0');
        /* Don't free int_str; keep ungrouped copy for parts */
        intString = (char *)groupDb.buffer;
        intLength = (int)groupDb.size - 1;
        /* group_db.buf is now owned by int_str, don't free group_db separately */
        groupDb.buffer = NULL;
        groupDb.size = 0;

        /* Apply pattern */
        {
            const char *p = pattern;
            const char *next;
            while (*p) {
                if (strstart(p, "{number}", &next)) {
                    dynamicBufferPutstr(&db, intString);
                    if (!JS_IsUndefined(parts)) {
                        if (s->useGrouping != NF_GROUPING_FALSE_BOOL) {
                            int min2 = (s->useGrouping == NF_GROUPING_MIN2);
                            numberFormatAddGroupedIntegerParts(context, parts, ungroupedIntString, ungroupedIntLength, NS_GROUP(ldata->symbols), min2,
                                                         ldata->groupSize1, ldata->groupSize2);
                        } else {
                            numberFormatAddPart(context, parts, CSTR("integer"), CString::FromNul(ungroupedIntString, CSTRING_MAX_LEN));
                        }
                    }
                    if (fracLength > 0) {
                        dynamicBufferPutstr(&db, NS_DECIMAL(ldata->symbols));
                        dynamicBufferPutstr(&db, fracString);
                        if (!JS_IsUndefined(parts)) {
                            numberFormatAddPart(context, parts, CSTR("decimal"), CString::FromNul(NS_DECIMAL(ldata->symbols), CSTRING_MAX_LEN));
                            numberFormatAddPart(context, parts, CSTR("fraction"), CString::FromNul(fracString, CSTRING_MAX_LEN));
                        }
                    }
                    p = next;
                } else if (strstart(p, "{plusSign}", &next)) {
                    if (!is_negative) {
                        if (s->signDisplay == NF_SIGNDISPLAY_ALWAYS ||
                            (s->signDisplay == NF_SIGNDISPLAY_EXCEPTZERO && !is_zero)) {
                            dynamicBufferPutstr(&db, NS_PLUS(ldata->symbols));
                            if (!JS_IsUndefined(parts))
                                numberFormatAddPart(context, parts, CSTR("plusSign"), CString::FromNul(NS_PLUS(ldata->symbols), CSTRING_MAX_LEN));
                        }
                    }
                    p = next;
                } else if (strstart(p, "{minusSign}", &next)) {
                    if (is_negative) {
                        int show = 0;
                        if (s->signDisplay == NF_SIGNDISPLAY_ALWAYS) show = 1;
                        else if (s->signDisplay == NF_SIGNDISPLAY_AUTO) show = 1;
                        else if (s->signDisplay == NF_SIGNDISPLAY_EXCEPTZERO && !is_zero) show = 1;
                        else if (s->signDisplay == NF_SIGNDISPLAY_NEGATIVE && !is_zero) show = 1;
                        if (show) {
                            dynamicBufferPutstr(&db, NS_MINUS(ldata->symbols));
                            if (!JS_IsUndefined(parts))
                                numberFormatAddPart(context, parts, CSTR("minusSign"), CString::FromNul(NS_MINUS(ldata->symbols), CSTRING_MAX_LEN));
                        }
                    }
                    p = next;
                } else if (strstart(p, "{percentSign}", &next)) {
                    dynamicBufferPutstr(&db, NS_PERCENT(ldata->symbols));
                    if (!JS_IsUndefined(parts))
                        numberFormatAddPart(context, parts, CSTR("percentSign"), CString::FromNul(NS_PERCENT(ldata->symbols), CSTRING_MAX_LEN));
                    p = next;
                } else if (strstart(p, "{currency}", &next)) {
                    if (s->currency) {
                        const char *currencyString;
                        if (s->currencyDisplay == NF_CURRENCYDISPLAY_CODE)
                            currencyString = s->currency;
                        else
                            currencyString = jsIntlGetCurrencySymbol(s->currency, s->locale);
                        dynamicBufferPutstr(&db, currencyString);
                        if (!JS_IsUndefined(parts))
                            numberFormatAddPart(context, parts, CSTR("currency"), CString::FromNul(currencyString, CSTRING_MAX_LEN));
                    }
                    p = next;
                } else {
                    const char *litStart = p;
                    while (*p && !strstart(p, "{", &next)) {
                        p++;
                    }
                    if (*p) {
                        dynamicBufferPut(&db, (const uint8_t *)litStart, (size_t)(p - litStart));
                    } else {
                        dynamicBufferPutstr(&db, litStart);
                    }
                    if (!JS_IsUndefined(parts)) {
                        int litLength = (int)(p - litStart);
                        if (litLength > 0) {
                            char *lit = (char*)jsMalloc(context, (size_t)litLength + 1);
                            if (lit) {
                                memcpy(lit, litStart, (size_t)litLength);
                                lit[litLength] = '\0';
                                numberFormatAddPart(context, parts, CSTR("literal"), CString::FromNul(lit, CSTRING_MAX_LEN));
                                jsFree(context, lit);
                            }
                        }
                    }
                }
            }
        }

        dynamicBufferPutc(&db, '\0');
        returnValue = numberFormatFinishWithDigits(context, &db, s->numberingSystem);
        jsFree(context, ungroupedIntString);
        goto cleanup;
    }

fail:
    returnValue = JS_EXCEPTION;
cleanup:
    dynamicBufferFree(&db);
    jsFree(context, fracString);
    jsFree(context, intString);
    return returnValue;
}

/* Format scientific or engineering notation */
static JSValue intlMathValueFormatScientific(JSContext *context, IntlMV *mv, JSNumberFormatData *s,
                                          const LocaleData *ldata, int isEngineering,
                                          JSValue parts)
{
    DynBuf db;
    JSValue returnValue;
    int totalExp = (int)(mv->exponent + mv->num_digits - 1);
    int engExp;
    int digitsBefore;
    int is_negative = mv->sign;
    int is_zero = (mv->num_digits == 1 && mv->digits[0] == '0');
    const char *signString = "";
    int i;

    jsIntlDynamicBufferInitialize(context, &db);

    if (isEngineering) {
        if (totalExp >= 0) {
            engExp = (totalExp / 3) * 3;
        } else {
            engExp = ((totalExp - 2) / 3) * 3;
        }
        digitsBefore = totalExp - engExp + 1;
    } else {
        engExp = totalExp;
        digitsBefore = 1;
    }

    /* Determine sign */
    if (s->signDisplay == NF_SIGNDISPLAY_NEVER) {
        signString = "";
    } else if (s->signDisplay == NF_SIGNDISPLAY_ALWAYS) {
        signString = is_negative ? NS_MINUS(ldata->symbols) : NS_PLUS(ldata->symbols);
    } else if (s->signDisplay == NF_SIGNDISPLAY_EXCEPTZERO) {
        if (!is_zero)
            signString = is_negative ? NS_MINUS(ldata->symbols) : NS_PLUS(ldata->symbols);
    } else if (s->signDisplay == NF_SIGNDISPLAY_NEGATIVE) {
        if (is_negative && !is_zero)
            signString = NS_MINUS(ldata->symbols);
    } else {
        /* auto */
        if (is_negative)
            signString = NS_MINUS(ldata->symbols);
    }

    if (signString[0]) {
        dynamicBufferPutstr(&db, signString);
        if (!JS_IsUndefined(parts))
            numberFormatAddPart(context, parts, is_negative ? CSTR("minusSign") : CSTR("plusSign"), CString::FromNul(signString, CSTRING_MAX_LEN));
    }

    /* Integer part of mantissa */
    {
        char *intBuffer = (char*)jsMalloc(context, (size_t)digitsBefore + 1);
        int n;
        if (!intBuffer) goto sciFail;
        n = minimumInt(digitsBefore, mv->num_digits);
        memcpy(intBuffer, mv->digits, n);
        while (n < digitsBefore)
            intBuffer[n++] = '0';
        intBuffer[n] = '\0';
        dynamicBufferPutstr(&db, intBuffer);
        if (!JS_IsUndefined(parts))
            numberFormatAddPart(context, parts, CSTR("integer"), CString::FromNul(intBuffer, CSTRING_MAX_LEN));
        jsFree(context, intBuffer);
    }

    /* Fraction part */
    if (mv->num_digits > digitsBefore) {
        int fracLength = (int)(mv->num_digits - digitsBefore);
        char *fracBuffer = (char*)jsMalloc(context, (size_t)fracLength + 1);
        if (!fracBuffer) goto sciFail;
        memcpy(fracBuffer, mv->digits + digitsBefore, (size_t)fracLength);
        fracBuffer[fracLength] = '\0';

        /* Strip trailing zeros down to minimumFractionDigits */
        if (fracLength > s->minimumFractionDigits) {
            while (fracLength > s->minimumFractionDigits && fracBuffer[fracLength - 1] == '0')
                fracLength--;
            fracBuffer[fracLength] = '\0';
        }

        if (fracLength > 0) {
            dynamicBufferPutstr(&db, NS_DECIMAL(ldata->symbols));
            dynamicBufferPutstr(&db, fracBuffer);
            if (!JS_IsUndefined(parts)) {
                numberFormatAddPart(context, parts, CSTR("decimal"), CString::FromNul(NS_DECIMAL(ldata->symbols), CSTRING_MAX_LEN));
                numberFormatAddPart(context, parts, CSTR("fraction"), CString::FromNul(fracBuffer, CSTRING_MAX_LEN));
            }
        }
        jsFree(context, fracBuffer);
    }

    /* Exponent */
    dynamicBufferPutstr(&db, "E");
    if (!JS_IsUndefined(parts))
        numberFormatAddPart(context, parts, CSTR("exponentSeparator"), CSTR("E"));

    if (engExp < 0) {
        dynamicBufferPutstr(&db, "-");
        if (!JS_IsUndefined(parts))
            numberFormatAddPart(context, parts, CSTR("exponentMinusSign"), CSTR("-"));
        engExp = -engExp;
    }

    {
        char expBuffer[32];
        int n = engExp;
        int exp_len = 0;
        if (n == 0) {
            expBuffer[0] = '0';
            exp_len = 1;
        } else {
            while (n > 0) {
                expBuffer[exp_len++] = (char)('0' + (n % 10));
                n /= 10;
            }
            for (i = 0; i < exp_len / 2; i++) {
                char t = expBuffer[i];
                expBuffer[i] = expBuffer[exp_len - 1 - i];
                expBuffer[exp_len - 1 - i] = t;
            }
        }
        expBuffer[exp_len] = '\0';
        dynamicBufferPutstr(&db, expBuffer);
        if (!JS_IsUndefined(parts))
            numberFormatAddPart(context, parts, CSTR("exponentInteger"), CString::FromNul(expBuffer, CSTRING_MAX_LEN));
    }

    dynamicBufferPutc(&db, '\0');
    returnValue = numberFormatFinishWithDigits(context, &db, s->numberingSystem);
    goto sciCleanup;

sciFail:
    returnValue = JS_EXCEPTION;
sciCleanup:
    dynamicBufferFree(&db);
    return returnValue;
}

static int intlMathValueIsAtLeastScale(IntlMV *mv, int scaleExp)
{
    int expDiff = (int)(mv->exponent - scaleExp);
    if (expDiff >= 0)
        return 1;
    int thresholdDigitCount = -expDiff + 1; /* number of digits in 10^(-exp_diff) */
    if (mv->num_digits > thresholdDigitCount)
        return 1;
    if (mv->num_digits < thresholdDigitCount)
        return 0;
    return 1;
}

static JSValue intlMathValueFormatCompact(JSContext *context, IntlMV *mv, JSNumberFormatData *s,
                                       const LocaleData *ldata, JSValue parts)
{
    const CompactDecimalPattern *cp = NULL;
    const char *patString = NULL;
    int scaleExp = 0;
    int i;
    JSNumberFormatData s2;
    IntlMV scaledMathValue = {};
    JSValue numberString = JS_UNDEFINED;
    const char *numberCString = NULL;
    const char *suffixStart = NULL;
    JSValue returnValue = JS_EXCEPTION;
    DynBuf db;

    for (i = ldata->numCompactPatterns - 1; i >= 0; i--) {
        const CompactDecimalPattern *p = &ldata->compactPatterns[i];
        int use = 0;
        if (s->compactDisplay == NF_COMPACT_LONG) {
            if (p->longPattern) use = 1;
        } else {
            if (p->shortPattern) use = 1;
        }
        if (use && intlMathValueIsAtLeastScale(mv, p->scaleExp)) {
            cp = p;
            scaleExp = p->scaleExp;
            patString = (s->compactDisplay == NF_COMPACT_LONG) ? p->longPattern : p->shortPattern;
            break;
        }
    }

    if (!cp) {
        return intlMathValueFormatStandard(context, mv, s, ldata, 1, parts);
    }

    scaledMathValue.kind = mv->kind;
    scaledMathValue.sign = mv->sign;
    scaledMathValue.digits = context->Strdup(CString::FromNul(mv->digits, CSTRING_MAX_LEN));
    if (!scaledMathValue.digits)
        return JS_EXCEPTION;
    scaledMathValue.num_digits = mv->num_digits;
    scaledMathValue.exponent = mv->exponent - scaleExp;

    {
        int intDigits = scaledMathValue.num_digits + scaledMathValue.exponent;
        int compact_maxFD, compact_minFD;
        if (intDigits <= 0) intDigits = 0;
        if (intDigits == 1) {
            compact_maxFD = 1;
            compact_minFD = 0;
        } else {
            compact_maxFD = 0;
            compact_minFD = 0;
        }

        s2 = *s;
        s2.style = NF_STYLE_DECIMAL;
        s2.currency = NULL;
        s2.unit = NULL;
        s2.maximumFractionDigits = compact_maxFD;
        s2.minimumFractionDigits = compact_minFD;

        if (intlMathValueRoundFraction(context, &scaledMathValue, compact_maxFD, compact_minFD, 1, s->roundingMode)) {
            intlMathValueFree(context, &scaledMathValue);
            return JS_EXCEPTION;
        }
    }

    if (scaledMathValue.num_digits == 1 && scaledMathValue.digits[0] == '0') {
        intlMathValueFree(context, &scaledMathValue);
        return intlMathValueFormatStandard(context, mv, s, ldata, 1, parts);
    }

    numberString = intlMathValueFormatStandard(context, &scaledMathValue, &s2, ldata, 1, parts);
    if (JS_IsException(numberString)) {
        intlMathValueFree(context, &scaledMathValue);
        return numberString;
    }
    numberCString = context->ToCString(numberString);
    if (!numberCString) {
        intlMathValueFree(context, &scaledMathValue);
        context->FreeValue(numberString);
        return JS_EXCEPTION;
    }

    jsIntlDynamicBufferInitialize(context, &db);

    {
        const char *p = patString;
        while (*p) {
            if (p[0] == '{' && p[1] == '0' && p[2] == '}') {
                suffixStart = p + 3;
                break;
            }
            p++;
        }
        if (suffixStart) {
            dynamicBufferPut(&db, (const uint8_t *)patString, (size_t)(suffixStart - patString - 3));
            dynamicBufferPutstr(&db, numberCString);
            dynamicBufferPutstr(&db, suffixStart);
        } else {
            dynamicBufferPutstr(&db, patString);
            dynamicBufferPutstr(&db, numberCString);
        }
    }

    dynamicBufferPutc(&db, '\0');
    returnValue = numberFormatFinishWithDigits(context, &db, s->numberingSystem);

    if (!JS_IsUndefined(parts) && suffixStart) {
        const char *p = suffixStart;
        while (*p) {
            if (*p == ' ') {
                numberFormatAddPart(context, parts, CSTR("literal"), CSTR(" "));
                p++;
            } else if ((unsigned char)p[0] == 0xC2 && (unsigned char)p[1] == 0xA0) {
                numberFormatAddPart(context, parts, CSTR("literal"), CSTR("\xC2\xA0"));
                p += 2;
            } else {
                break;
            }
        }
        if (*p) {
            numberFormatAddPart(context, parts, CSTR("compact"), CString::FromNul(p, CSTRING_MAX_LEN));
        }
    }

    context->FreeCString(numberCString);
    context->FreeValue(numberString);
    intlMathValueFree(context, &scaledMathValue);
    return returnValue;
}

static JSValue intlMathValueFormatUnit(JSContext *context, IntlMV *mv, JSNumberFormatData *s,
                                    const LocaleData *ldata, JSValue parts)
{
    const UnitPatternEntry *entry = findUnitPattern(s->locale, s->unit);
    const char *unitPattern;
    const char *numberPosition;
    const char *prefix;
    int prefix_len;
    const char *suffix;
    JSValue numberString = JS_UNDEFINED;
    DynBuf db;
    JSValue returnValue = JS_UNDEFINED;
    int hasParts = !JS_IsUndefined(parts);

    if (entry)
        unitPattern = getUnitPattern(entry, s->unitDisplay, unitValueIsOne(mv));
    else
        unitPattern = NULL;

    if (!unitPattern) {
        /* Fallback: decimal + " " + unit identifier */
        JSNumberFormatData s2 = *s;
        s2.style = NF_STYLE_DECIMAL;
        numberString = intlMathValueFormatStandard(context, mv, &s2, ldata, 1, parts);
        if (JS_IsException(numberString))
            return numberString;

        jsIntlDynamicBufferInitialize(context, &db);
        {
            const char *str = context->ToCString(numberString);
            if (str) {
                dynamicBufferPutstr(&db, str);
                dynamicBufferPutstr(&db, " ");
                dynamicBufferPutstr(&db, s->unit);
                context->FreeCString(str);
            }
        }
        dynamicBufferPutc(&db, '\0');
        if (dynamicBufferError(&db)) {
            dynamicBufferFree(&db);
            context->FreeValue(numberString);
            return JS_EXCEPTION;
        }
        returnValue = context->NewString(CString::FromNul((const char *)db.buffer, db.size));
        dynamicBufferFree(&db);
        context->FreeValue(numberString);

        if (hasParts) {
            numberFormatAddPart(context, parts, CSTR("literal"), CSTR(" "));
            numberFormatAddPart(context, parts, CSTR("unit"), CString::FromNul(s->unit, CSTRING_MAX_LEN));
        }
        return returnValue;
    }

    numberPosition = strstr(unitPattern, "{number}");
    if (!numberPosition) {
        JSNumberFormatData s2 = *s;
        s2.style = NF_STYLE_DECIMAL;
        return intlMathValueFormatStandard(context, mv, &s2, ldata, 1, parts);
    }

    prefix = unitPattern;
    prefix_len = (int)(numberPosition - unitPattern);
    suffix = numberPosition + (sizeof("{number}") - 1);

    jsIntlDynamicBufferInitialize(context, &db);

    /* Prefix */
    if (prefix_len > 0)
        dynamicBufferPut(&db, (const uint8_t *)prefix, (size_t)prefix_len);

    if (hasParts && prefix_len > 0) {
        const char *prefixUnit = prefix + prefix_len;
        while (prefixUnit > prefix && prefixUnit[-1] == ' ') prefixUnit--;
        int prefixSpaceLength = (int)(prefix_len - (prefixUnit - prefix));
        if (prefixUnit > prefix) {
            char *unitString = context->Strdup(CString(prefix, (size_t)(prefixUnit - prefix)));
            if (unitString) {
                numberFormatAddPart(context, parts, CSTR("unit"), CString::FromNul(unitString, CSTRING_MAX_LEN));
                jsFree(context, unitString);
            }
        }
        if (prefixSpaceLength > 0) {
            char *spaceString = context->Strdup(CString(prefixUnit, (size_t)prefixSpaceLength));
            if (spaceString) {
                numberFormatAddPart(context, parts, CSTR("literal"), CString::FromNul(spaceString, CSTRING_MAX_LEN));
                jsFree(context, spaceString);
            }
        }
    }

    /* Number (formatted as decimal) */
    {
        JSNumberFormatData s2 = *s;
        s2.style = NF_STYLE_DECIMAL;
        numberString = intlMathValueFormatStandard(context, mv, &s2, ldata, 1, hasParts ? parts : JS_UNDEFINED);
        if (JS_IsException(numberString)) {
            dynamicBufferFree(&db);
            return numberString;
        }
        {
            const char *str = context->ToCString(numberString);
            if (str) {
                dynamicBufferPutstr(&db, str);
                context->FreeCString(str);
            }
        }
        context->FreeValue(numberString);
    }

    /* Suffix */
    if (*suffix)
        dynamicBufferPutstr(&db, suffix);
    dynamicBufferPutc(&db, '\0');
    if (dynamicBufferError(&db)) {
        dynamicBufferFree(&db);
        return JS_EXCEPTION;
    }
    returnValue = context->NewString(CString::FromNul((const char *)db.buffer, db.size));
    dynamicBufferFree(&db);

    if (hasParts && *suffix) {
        const char *unitText = suffix;
        while (*unitText == ' ') unitText++;
        int spaceLength = (int)(unitText - suffix);
        if (spaceLength > 0) {
            char *spaceString = context->Strdup(CString(suffix, (size_t)spaceLength));
            if (spaceString) {
                numberFormatAddPart(context, parts, CSTR("literal"), CString::FromNul(spaceString, CSTRING_MAX_LEN));
                jsFree(context, spaceString);
            }
        }
        if (*unitText) {
            numberFormatAddPart(context, parts, CSTR("unit"), CString::FromNul(unitText, CSTRING_MAX_LEN));
        }
    }

    return returnValue;
}

/* Internal format helper: returns JSValue string.
   If out_parts is non-NULL, also fills the parts array. */
static JSValue jsNumberformatFormatInternal2(JSContext *context, JSNumberFormatData *s,
                                                 int argumentCount, JSValueConst *argumentValues,
                                                 JSValue *outParts)
{
    const LocaleData *ldata;
    IntlMV mv = {};
    JSValue returnValue;
    DynBuf db;
    const char *signString = "";
    int is_negative, is_zero;
    int stripTrailingZeros = 1;

    if (!s)
        return JS_EXCEPTION;

    ldata = jsIntlFindLocaleData(s->locale);

    if (argumentCount == 0) {
        mv.kind = INTL_MV_NAN;
    } else {
        if (intlMathValueInitializeFromValue(context, argumentValues[0], &mv))
            return JS_EXCEPTION;
    }

    JSValue parts = JS_UNDEFINED;
    if (outParts) {
        parts = *outParts;
    }

    /* Handle NaN and Infinity */
    if (mv.kind == INTL_MV_NAN || mv.kind == INTL_MV_INFINITY) {
        jsIntlDynamicBufferInitialize(context, &db);
        is_negative = mv.sign;
        if (s->signDisplay == NF_SIGNDISPLAY_ALWAYS) {
            signString = is_negative ? NS_MINUS(ldata->symbols) : NS_PLUS(ldata->symbols);
        } else if (s->signDisplay == NF_SIGNDISPLAY_EXCEPTZERO) {
            if (mv.kind != INTL_MV_NAN)
                signString = is_negative ? NS_MINUS(ldata->symbols) : NS_PLUS(ldata->symbols);
        } else if (s->signDisplay == NF_SIGNDISPLAY_NEGATIVE) {
            if (is_negative)
                signString = NS_MINUS(ldata->symbols);
        } else if (s->signDisplay == NF_SIGNDISPLAY_NEVER) {
            signString = "";
        } else {
            if (is_negative)
                signString = NS_MINUS(ldata->symbols);
        }
        if (signString[0]) {
            dynamicBufferPutstr(&db, signString);
            if (!JS_IsUndefined(parts))
                numberFormatAddPart(context, parts, is_negative ? CSTR("minusSign") : CSTR("plusSign"), CString::FromNul(signString, CSTRING_MAX_LEN));
        }
        {
            const char *symbol = (mv.kind == INTL_MV_NAN) ?
                (NS_NAN(ldata->symbols) ? NS_NAN(ldata->symbols) : "NaN") :
                (NS_INFINITY(ldata->symbols) ? NS_INFINITY(ldata->symbols) : "∞");
            dynamicBufferPutstr(&db, symbol);
            if (!JS_IsUndefined(parts))
                numberFormatAddPart(context, parts, mv.kind == INTL_MV_NAN ? CSTR("nan") : CSTR("infinity"), CString::FromNul(symbol, CSTRING_MAX_LEN));
        }
        dynamicBufferPutc(&db, '\0');
        returnValue = numberFormatFinishWithDigits(context, &db, s->numberingSystem);
        intlMathValueFree(context, &mv);
        return returnValue;
    }

    is_negative = mv.sign;
    is_zero = (mv.num_digits == 1 && mv.digits[0] == '0');

    /* For percent style, multiply by 100 via exponent adjustment */
    if (s->style == NF_STYLE_PERCENT && !is_zero) {
        mv.exponent += 2;
    }

    /* Apply rounding based on roundingPriority and significant digits options */
    if (s->roundingPriority == NF_ROUNDINGPRIORITY_AUTO &&
        (s->hasMinimumSignificantDigits || s->hasMaximumSignificantDigits)) {
        /* auto with significant digits: ignore fraction digits */
        stripTrailingZeros = 0;
        if (intlMathValueRoundSignificant(context, &mv, s->maximumSignificantDigits,
                                       s->minimumSignificantDigits,
                                       s->roundingMode)) {
            intlMathValueFree(context, &mv);
            return JS_EXCEPTION;
        }
    } else if (s->roundingPriority == NF_ROUNDINGPRIORITY_MOREPRECISION ||
               s->roundingPriority == NF_ROUNDINGPRIORITY_LESSPRECISION) {
        /* Compute both and pick based on RoundingMagnitude */
        IntlMV mathValueSignature = {}, mathValueFrac = {};
        int rmSignature, rmFrac;
        int fixedIsMorePrecise;
        int useFrac;

        /* Copy mv for significant-digit rounding */
        mathValueSignature.kind = mv.kind;
        mathValueSignature.sign = mv.sign;
        mathValueSignature.digits = context->Strdup(CString::FromNul(mv.digits, CSTRING_MAX_LEN));
        if (!mathValueSignature.digits) goto precisionFail;
        mathValueSignature.num_digits = mv.num_digits;
        mathValueSignature.exponent = mv.exponent;

        if (intlMathValueRoundSignificant(context, &mathValueSignature, s->maximumSignificantDigits,
                                       s->minimumSignificantDigits,
                                       s->roundingMode)) {
            intlMathValueFree(context, &mathValueSignature);
            goto precisionFail;
        }

        /* Copy mv for fraction-digit rounding */
        mathValueFrac.kind = mv.kind;
        mathValueFrac.sign = mv.sign;
        mathValueFrac.digits = context->Strdup(CString::FromNul(mv.digits, CSTRING_MAX_LEN));
        if (!mathValueFrac.digits) {
            intlMathValueFree(context, &mathValueSignature);
            goto precisionFail;
        }
        mathValueFrac.num_digits = mv.num_digits;
        mathValueFrac.exponent = mv.exponent;

        if (intlMathValueRoundFraction(context, &mathValueFrac, s->maximumFractionDigits,
                                    s->minimumFractionDigits, s->roundingIncrement,
                                    s->roundingMode)) {
            intlMathValueFree(context, &mathValueSignature);
            intlMathValueFree(context, &mathValueFrac);
            goto precisionFail;
        }

        /* RoundingMagnitude for ToRawPrecision: e - p + 1 = exponent + num_digits - maxSD */
        rmSignature = mathValueSignature.exponent + mathValueSignature.num_digits - s->maximumSignificantDigits;
        /* RoundingMagnitude for ToRawFixed: -maxFD */
        rmFrac = -s->maximumFractionDigits;

        fixedIsMorePrecise = (rmFrac < rmSignature);

        if (s->roundingPriority == NF_ROUNDINGPRIORITY_MOREPRECISION)
            useFrac = fixedIsMorePrecise;
        else
            useFrac = !fixedIsMorePrecise;

        if (useFrac) {
            intlMathValueFree(context, &mathValueSignature);
            intlMathValueFree(context, &mv);
            mv = mathValueFrac;
            stripTrailingZeros = 1;
        } else {
            intlMathValueFree(context, &mathValueFrac);
            intlMathValueFree(context, &mv);
            mv = mathValueSignature;
            stripTrailingZeros = 0;
        }
        goto precisionDone;
    precisionFail:
        intlMathValueFree(context, &mv);
        return JS_EXCEPTION;
    precisionDone:
        ;
    } else {
        /* fraction digits only */
        if (s->notation != NF_NOTATION_SCIENTIFIC && s->notation != NF_NOTATION_ENGINEERING) {
            if (intlMathValueRoundFraction(context, &mv, s->maximumFractionDigits,
                                        s->minimumFractionDigits, s->roundingIncrement,
                                        s->roundingMode)) {
                intlMathValueFree(context, &mv);
                return JS_EXCEPTION;
            }
        }
    }

    /* Re-check zero after rounding */
    is_zero = (mv.num_digits == 1 && mv.digits[0] == '0');

    /* For scientific/engineering notation, round mantissa to desired significant digits */
    if (s->notation == NF_NOTATION_SCIENTIFIC || s->notation == NF_NOTATION_ENGINEERING) {
        int totalExp = (int)(mv.exponent + mv.num_digits - 1);
        int engExp;
        int digitsBefore;
        int desiredSignatureDigits;

        if (s->notation == NF_NOTATION_ENGINEERING) {
            if (totalExp >= 0) {
                engExp = (totalExp / 3) * 3;
            } else {
                engExp = ((totalExp - 2) / 3) * 3;
            }
            digitsBefore = totalExp - engExp + 1;
        } else {
            digitsBefore = 1;
        }

        if (s->hasMaximumSignificantDigits || s->hasMinimumSignificantDigits) {
            desiredSignatureDigits = s->maximumSignificantDigits;
        } else {
            desiredSignatureDigits = digitsBefore + s->maximumFractionDigits;
        }

        if (desiredSignatureDigits > 0 && desiredSignatureDigits < 100) {
            if (intlMathValueRoundSignificant(context, &mv, desiredSignatureDigits,
                                           s->minimumSignificantDigits,
                                           s->roundingMode)) {
                intlMathValueFree(context, &mv);
                return JS_EXCEPTION;
            }
        }
        /* Re-check zero after re-rounding */
        is_zero = (mv.num_digits == 1 && mv.digits[0] == '0');
        returnValue = intlMathValueFormatScientific(context, &mv, s, ldata,
                                         s->notation == NF_NOTATION_ENGINEERING,
                                         parts);
        intlMathValueFree(context, &mv);
        return returnValue;
    }

    if (s->notation == NF_NOTATION_COMPACT) {
        returnValue = intlMathValueFormatCompact(context, &mv, s, ldata, parts);
        intlMathValueFree(context, &mv);
        return returnValue;
    }

    if (s->style == NF_STYLE_UNIT && s->unit) {
        returnValue = intlMathValueFormatUnit(context, &mv, s, ldata, parts);
        intlMathValueFree(context, &mv);
        return returnValue;
    }

    /* Format using intl_mv_format_standard */
    returnValue = intlMathValueFormatStandard(context, &mv, s, ldata, stripTrailingZeros, parts);
    intlMathValueFree(context, &mv);
    return returnValue;
}

static JSValue jsNumberformatFormatInternal(JSContext *context, JSNumberFormatData *s,
                                                int argumentCount, JSValueConst *argumentValues)
{
    return jsNumberformatFormatInternal2(context, s, argumentCount, argumentValues, NULL);
}

/* Number format function - called via JS_NewCFunctionData */
static JSValue jsNumberformatBoundFormat(JSContext *context, JSValueConst thisValue,
                                             int argumentCount, JSValueConst *argumentValues,
                                             int magic, JSValue *functionData)
{
    (void)thisValue;
    (void)magic;
    JSNumberFormatData *s = (JSNumberFormatData*)context->GetOpaque2(functionData[0], jsNumberformatClassId);
    if (!s)
        return JS_EXCEPTION;
    return jsNumberformatFormatInternal(context, s, argumentCount, argumentValues);
}

/* getter for Intl.NumberFormat.prototype.format */
static JSValue jsNumberformatGetFormat(JSContext *context, JSValueConst thisValue)
{
    JSValue bound;
    JSNumberFormatData *s;
    JSValue unwrapped = jsNumberformatUnwrap(context, thisValue);
    if (JS_IsException(unwrapped))
        return unwrapped;
    s = (JSNumberFormatData*)context->GetOpaque2(unwrapped, jsNumberformatClassId);
    if (!s) {
        context->FreeValue(unwrapped);
        return JS_EXCEPTION;
    }

    /* Check cached bound function */
    bound = context->GetPropertyStr(unwrapped, CSTR("__boundFormat__"));
    if (!JS_IsUndefined(bound) && JS_IsFunction(context, bound)) {
        context->FreeValue(unwrapped);
        return bound;
    }
    context->FreeValue(bound);

    /* Create bound function using func_data to store the instance */
    {
        JSValue data[1];
        JSValue returnValue;
        data[0] = unwrapped;
        bound = context->NewCFunctionData(jsNumberformatBoundFormat, 1, 0, 1, data);
        if (JS_IsException(bound)) {
            context->FreeValue(unwrapped);
            return bound;
        }
        /* Cache it */
        context->SetPropertyStr(unwrapped, CSTR("__boundFormat__"),
                          context->DupValue(bound));
        returnValue = context->DupValue(bound);
        context->FreeValue(bound);
        context->FreeValue(unwrapped);
        return returnValue;
    }
}

/* prototype method: formatToParts */
static JSValue js_numberformat_formatToParts(JSContext *context, JSValueConst thisValue,
                                              int argumentCount, JSValueConst *argumentValues)
{
    JSValue parts, str;
    JSNumberFormatData *s;
    JSValue unwrapped = jsNumberformatUnwrap(context, thisValue);
    if (JS_IsException(unwrapped))
        return unwrapped;
    s = (JSNumberFormatData*)context->GetOpaque2(unwrapped, jsNumberformatClassId);
    if (!s) {
        context->FreeValue(unwrapped);
        return JS_EXCEPTION;
    }

    parts = context->NewArray();
    if (JS_IsException(parts)) {
        context->FreeValue(unwrapped);
        return parts;
    }

    str = jsNumberformatFormatInternal2(context, s, argumentCount, argumentValues, &parts);
    if (JS_IsException(str)) {
        context->FreeValue(parts);
        context->FreeValue(unwrapped);
        return str;
    }
    context->FreeValue(str);
    context->FreeValue(unwrapped);
    return parts;
}

/* prototype method: formatRange */
static int js_numberformat_formatRange_validate(JSContext *context, int argumentCount, JSValueConst *argumentValues)
{
    int i;
    IntlMV mv;

    if (JS_IsUndefined(argumentValues[0]) || JS_IsUndefined(argumentValues[1]))
        return context->ThrowTypeError("start and end must be defined"), -1;

    for (i = 0; i < 2; i++) {
        JSValue prim = context->ToPrimitive(argumentValues[i], JS_HINT_NUMBER);
        if (JS_IsException(prim))
            return -1;
        if (JS_IsSymbol(prim)) {
            context->FreeValue(prim);
            return context->ThrowTypeError("cannot convert symbol to number"), -1;
        }
        context->FreeValue(prim);
    }

    /* Check for NaN per PartitionNumberRangePattern */
    for (i = 0; i < 2; i++) {
        if (intlMathValueInitializeFromValue(context, argumentValues[i], &mv))
            return -1;
        if (mv.kind == INTL_MV_NAN) {
            intlMathValueFree(context, &mv);
            return context->ThrowRangeError("cannot format range with NaN"), -1;
        }
        intlMathValueFree(context, &mv);
    }

    return 0;
}

static JSValue js_numberformat_formatRangeToParts(JSContext *context, JSValueConst thisValue,
                                                   int argumentCount, JSValueConst *argumentValues);

static JSValue js_numberformat_formatRange(JSContext *context, JSValueConst thisValue,
                                            int argumentCount, JSValueConst *argumentValues)
{
    JSNumberFormatData *s;
    JSValue unwrapped = jsNumberformatUnwrap(context, thisValue);
    JSValue startParts = JS_UNDEFINED, endParts = JS_UNDEFINED;
    JSValue startStringValue = JS_UNDEFINED, endStringValue = JS_UNDEFINED;
    DynBuf db;
    int startLength = 0, endLength = 0;
    int i;
    int prefix_len = 0, suffix_len = 0;
    int sharePrefix = 0, shareSuffix = 0;
    const char *startCString = NULL, *endCString = NULL;
    const char *sep;

    if (JS_IsException(unwrapped))
        return unwrapped;
    s = (JSNumberFormatData*)context->GetOpaque2(unwrapped, jsNumberformatClassId);
    if (!s) {
        context->FreeValue(unwrapped);
        return JS_EXCEPTION;
    }
    if (js_numberformat_formatRange_validate(context, argumentCount, argumentValues) < 0) {
        context->FreeValue(unwrapped);
        return JS_EXCEPTION;
    }

    startParts = context->NewArray();
    if (JS_IsException(startParts))
        goto failRange;
    endParts = context->NewArray();
    if (JS_IsException(endParts))
        goto failRange;

    startStringValue = jsNumberformatFormatInternal2(context, s, 1, &argumentValues[0], &startParts);
    if (JS_IsException(startStringValue))
        goto failRange;
    endStringValue = jsNumberformatFormatInternal2(context, s, 1, &argumentValues[1], &endParts);
    if (JS_IsException(endStringValue))
        goto failRange;

    startCString = context->ToCString(startStringValue);
    endCString = context->ToCString(endStringValue);
    if (!startCString || !endCString)
        goto failRange;

    if (strcmp(startCString, endCString) == 0) {
        jsIntlDynamicBufferInitialize(context, &db);
        dynamicBufferPutstr(&db, "~");
        dynamicBufferPutstr(&db, startCString);
        dynamicBufferPutc(&db, '\0');
        if (dynamicBufferError(&db))
            goto failRange;
        {
            JSValue returnValue = context->NewString(CString::FromNul((const char *)db.buffer, db.size));
            dynamicBufferFree(&db);
            context->FreeCString(startCString);
            context->FreeCString(endCString);
            context->FreeValue(startStringValue);
            context->FreeValue(endStringValue);
            context->FreeValue(startParts);
            context->FreeValue(endParts);
            context->FreeValue(unwrapped);
            return returnValue;
        }
    }

    {
        JSValue lengthValue = context->GetPropertyStr(startParts, CSTR("length"));
        if (!JS_IsException(lengthValue)) {
            int64_t v;
            if (context->ToInt64(&v, lengthValue) == 0)
                startLength = (int)v;
            context->FreeValue(lengthValue);
        }
    }
    {
        JSValue lengthValue = context->GetPropertyStr(endParts, CSTR("length"));
        if (!JS_IsException(lengthValue)) {
            int64_t v;
            if (context->ToInt64(&v, lengthValue) == 0)
                endLength = (int)v;
            context->FreeValue(lengthValue);
        }
    }

    for (i = 0; i < startLength && i < endLength; i++) {
        JSValue stackPointer = context->GetPropertyUint32(startParts, (uint32_t)i);
        JSValue ep = context->GetPropertyUint32(endParts, (uint32_t)i);
        int eq = 0;
        if (!JS_IsException(stackPointer) && !JS_IsException(ep)) {
            JSValue st = context->GetPropertyStr(stackPointer, CSTR("type"));
            JSValue et = context->GetPropertyStr(ep, CSTR("type"));
            JSValue sv = context->GetPropertyStr(stackPointer, CSTR("value"));
            JSValue ev = context->GetPropertyStr(ep, CSTR("value"));
            if (!JS_IsException(st) && !JS_IsException(et) &&
                !JS_IsException(sv) && !JS_IsException(ev)) {
                const char *sct = context->ToCString(st);
                const char *ect = context->ToCString(et);
                const char *scv = context->ToCString(sv);
                const char *ecv = context->ToCString(ev);
                if (sct && ect && scv && ecv) {
                    if (!strcmp(sct, ect) && !strcmp(scv, ecv))
                        eq = 1;
                }
                context->FreeCString(sct);
                context->FreeCString(ect);
                context->FreeCString(scv);
                context->FreeCString(ecv);
            }
            context->FreeValue(st);
            context->FreeValue(et);
            context->FreeValue(sv);
            context->FreeValue(ev);
        }
        context->FreeValue(stackPointer);
        context->FreeValue(ep);
        if (!eq)
            break;
        prefix_len++;
    }

    for (i = 0; i < startLength - prefix_len && i < endLength - prefix_len; i++) {
        JSValue stackPointer = context->GetPropertyUint32(startParts, (uint32_t)(startLength - 1 - i));
        JSValue ep = context->GetPropertyUint32(endParts, (uint32_t)(endLength - 1 - i));
        int eq = 0;
        if (!JS_IsException(stackPointer) && !JS_IsException(ep)) {
            JSValue st = context->GetPropertyStr(stackPointer, CSTR("type"));
            JSValue et = context->GetPropertyStr(ep, CSTR("type"));
            JSValue sv = context->GetPropertyStr(stackPointer, CSTR("value"));
            JSValue ev = context->GetPropertyStr(ep, CSTR("value"));
            if (!JS_IsException(st) && !JS_IsException(et) &&
                !JS_IsException(sv) && !JS_IsException(ev)) {
                const char *sct = context->ToCString(st);
                const char *ect = context->ToCString(et);
                const char *scv = context->ToCString(sv);
                const char *ecv = context->ToCString(ev);
                if (sct && ect && scv && ecv) {
                    if (!strcmp(sct, ect) && !strcmp(scv, ecv))
                        eq = 1;
                }
                context->FreeCString(sct);
                context->FreeCString(ect);
                context->FreeCString(scv);
                context->FreeCString(ecv);
            }
            context->FreeValue(st);
            context->FreeValue(et);
            context->FreeValue(sv);
            context->FreeValue(ev);
        }
        context->FreeValue(stackPointer);
        context->FreeValue(ep);
        if (!eq)
            break;
        suffix_len++;
    }

    for (i = 0; i < prefix_len; i++) {
        JSValue stackPointer = context->GetPropertyUint32(startParts, (uint32_t)i);
        if (!JS_IsException(stackPointer)) {
            JSValue st = context->GetPropertyStr(stackPointer, CSTR("type"));
            if (!JS_IsException(st)) {
                const char *sct = context->ToCString(st);
                if (sct) {
                    if (!strcmp(sct, "plusSign") || !strcmp(sct, "minusSign"))
                        sharePrefix = 1;
                }
                context->FreeCString(sct);
            }
            context->FreeValue(st);
        }
        context->FreeValue(stackPointer);
    }

    for (i = 0; i < suffix_len; i++) {
        JSValue stackPointer = context->GetPropertyUint32(startParts, (uint32_t)(startLength - suffix_len + i));
        if (!JS_IsException(stackPointer)) {
            JSValue st = context->GetPropertyStr(stackPointer, CSTR("type"));
            if (!JS_IsException(st)) {
                const char *sct = context->ToCString(st);
                if (sct) {
                    if (!strcmp(sct, "currency") || !strcmp(sct, "percentSign") || !strcmp(sct, "unit"))
                        shareSuffix = 1;
                }
                context->FreeCString(sct);
            }
            context->FreeValue(st);
        }
        context->FreeValue(stackPointer);
    }

    if (strstart(s->locale, "pt", NULL) || strstart(s->locale, "pt-", NULL)) {
        sep = " - ";
    } else {
        if (sharePrefix || shareSuffix) {
            sep = "\u2013";
        } else {
            if (s->style == NF_STYLE_CURRENCY || s->style == NF_STYLE_UNIT || s->style == NF_STYLE_PERCENT) {
                sep = " \u2013 ";
            } else {
                sep = "\u2013";
            }
        }
    }

    jsIntlDynamicBufferInitialize(context, &db);

    for (i = 0; i < prefix_len; i++) {
        if (sharePrefix) {
            JSValue stackPointer = context->GetPropertyUint32(startParts, (uint32_t)i);
            if (!JS_IsException(stackPointer)) {
                JSValue sv = context->GetPropertyStr(stackPointer, CSTR("value"));
                if (!JS_IsException(sv)) {
                    const char *scv = context->ToCString(sv);
                    if (scv)
                        dynamicBufferPutstr(&db, scv);
                    context->FreeCString(scv);
                }
                context->FreeValue(sv);
            }
            context->FreeValue(stackPointer);
        }
    }

    for (i = sharePrefix ? prefix_len : 0; i < startLength - (shareSuffix ? suffix_len : 0); i++) {
        JSValue stackPointer = context->GetPropertyUint32(startParts, (uint32_t)i);
        if (!JS_IsException(stackPointer)) {
            JSValue sv = context->GetPropertyStr(stackPointer, CSTR("value"));
            if (!JS_IsException(sv)) {
                const char *scv = context->ToCString(sv);
                if (scv)
                    dynamicBufferPutstr(&db, scv);
                context->FreeCString(scv);
            }
            context->FreeValue(sv);
        }
        context->FreeValue(stackPointer);
    }

    dynamicBufferPutstr(&db, sep);

    for (i = sharePrefix ? prefix_len : 0; i < endLength - (shareSuffix ? suffix_len : 0); i++) {
        JSValue ep = context->GetPropertyUint32(endParts, (uint32_t)i);
        if (!JS_IsException(ep)) {
            JSValue ev = context->GetPropertyStr(ep, CSTR("value"));
            if (!JS_IsException(ev)) {
                const char *ecv = context->ToCString(ev);
                if (ecv)
                    dynamicBufferPutstr(&db, ecv);
                context->FreeCString(ecv);
            }
            context->FreeValue(ev);
        }
        context->FreeValue(ep);
    }

    for (i = 0; i < suffix_len; i++) {
        if (shareSuffix) {
            JSValue stackPointer = context->GetPropertyUint32(startParts, (uint32_t)(startLength - suffix_len + i));
            if (!JS_IsException(stackPointer)) {
                JSValue sv = context->GetPropertyStr(stackPointer, CSTR("value"));
                if (!JS_IsException(sv)) {
                    const char *scv = context->ToCString(sv);
                    if (scv)
                        dynamicBufferPutstr(&db, scv);
                    context->FreeCString(scv);
                }
                context->FreeValue(sv);
            }
            context->FreeValue(stackPointer);
        }
    }

    dynamicBufferPutc(&db, '\0');
    if (dynamicBufferError(&db)) {
        dynamicBufferFree(&db);
        goto failRange;
    }
    {
        JSValue returnValue = context->NewString(CString::FromNul((const char *)db.buffer, db.size));
        dynamicBufferFree(&db);
        context->FreeCString(startCString);
        context->FreeCString(endCString);
        context->FreeValue(startStringValue);
        context->FreeValue(endStringValue);
        context->FreeValue(startParts);
        context->FreeValue(endParts);
        context->FreeValue(unwrapped);
        return returnValue;
    }

failRange:
    context->FreeCString(startCString);
    context->FreeCString(endCString);
    context->FreeValue(startStringValue);
    context->FreeValue(endStringValue);
    context->FreeValue(startParts);
    context->FreeValue(endParts);
    context->FreeValue(unwrapped);
    return JS_EXCEPTION;
}

/* prototype method: formatRangeToParts */
static JSValue js_numberformat_formatRangeToParts(JSContext *context, JSValueConst thisValue,
                                                   int argumentCount, JSValueConst *argumentValues)
{
    JSNumberFormatData *s;
    JSValue unwrapped = jsNumberformatUnwrap(context, thisValue);
    JSValue startParts = JS_UNDEFINED, endParts = JS_UNDEFINED, result = JS_EXCEPTION;
    int startLength = 0, endLength = 0;
    int i;
    int allEqual = 1;

    if (JS_IsException(unwrapped))
        return unwrapped;
    s = (JSNumberFormatData*)context->GetOpaque2(unwrapped, jsNumberformatClassId);
    if (!s) {
        context->FreeValue(unwrapped);
        return JS_EXCEPTION;
    }
    if (js_numberformat_formatRange_validate(context, argumentCount, argumentValues) < 0) {
        context->FreeValue(unwrapped);
        return JS_EXCEPTION;
    }

    startParts = context->NewArray();
    if (JS_IsException(startParts))
        goto failParts;
    endParts = context->NewArray();
    if (JS_IsException(endParts))
        goto failParts;

    {
        JSValue str1 = jsNumberformatFormatInternal2(context, s, 1, &argumentValues[0], &startParts);
        if (JS_IsException(str1))
            goto failParts;
        context->FreeValue(str1);
    }
    {
        JSValue str2 = jsNumberformatFormatInternal2(context, s, 1, &argumentValues[1], &endParts);
        if (JS_IsException(str2))
            goto failParts;
        context->FreeValue(str2);
    }

    {
        JSValue lengthValue = context->GetPropertyStr(startParts, CSTR("length"));
        if (!JS_IsException(lengthValue)) {
            int64_t v;
            if (context->ToInt64(&v, lengthValue) == 0)
                startLength = (int)v;
            context->FreeValue(lengthValue);
        }
    }
    {
        JSValue lengthValue = context->GetPropertyStr(endParts, CSTR("length"));
        if (!JS_IsException(lengthValue)) {
            int64_t v;
            if (context->ToInt64(&v, lengthValue) == 0)
                endLength = (int)v;
            context->FreeValue(lengthValue);
        }
    }

    if (startLength != endLength)
        allEqual = 0;
    else {
        for (i = 0; i < startLength; i++) {
            JSValue stackPointer = context->GetPropertyUint32(startParts, (uint32_t)i);
            JSValue ep = context->GetPropertyUint32(endParts, (uint32_t)i);
            int eq = 0;
            if (!JS_IsException(stackPointer) && !JS_IsException(ep)) {
                JSValue st = context->GetPropertyStr(stackPointer, CSTR("type"));
                JSValue et = context->GetPropertyStr(ep, CSTR("type"));
                JSValue sv = context->GetPropertyStr(stackPointer, CSTR("value"));
                JSValue ev = context->GetPropertyStr(ep, CSTR("value"));
                if (!JS_IsException(st) && !JS_IsException(et) &&
                    !JS_IsException(sv) && !JS_IsException(ev)) {
                    const char *sct = context->ToCString(st);
                    const char *ect = context->ToCString(et);
                    const char *scv = context->ToCString(sv);
                    const char *ecv = context->ToCString(ev);
                    if (sct && ect && scv && ecv) {
                        if (!strcmp(sct, ect) && !strcmp(scv, ecv))
                            eq = 1;
                    }
                    context->FreeCString(sct);
                    context->FreeCString(ect);
                    context->FreeCString(scv);
                    context->FreeCString(ecv);
                }
                context->FreeValue(st);
                context->FreeValue(et);
                context->FreeValue(sv);
                context->FreeValue(ev);
            }
            context->FreeValue(stackPointer);
            context->FreeValue(ep);
            if (!eq) {
                allEqual = 0;
                break;
            }
        }
    }

    result = context->NewArray();
    if (JS_IsException(result))
        goto failParts;

    if (allEqual && startLength > 0) {
        JSValue part = context->NewObject();
        if (JS_IsException(part))
            goto failParts;
        context->DefinePropertyValueStr(part, CSTR("type"), context->NewString(CSTR("approximatelySign")), JS_PROP_C_W_E);
        context->DefinePropertyValueStr(part, CSTR("value"), context->NewString(CSTR("~")), JS_PROP_C_W_E);
        context->DefinePropertyValueStr(part, CSTR("source"), context->NewString(CSTR("shared")), JS_PROP_C_W_E);
        context->DefinePropertyValueUint32(result, (uint32_t)0, part, JS_PROP_C_W_E);

        for (i = 0; i < startLength; i++) {
            JSValue stackPointer = context->GetPropertyUint32(startParts, (uint32_t)i);
            JSValue typeValue = context->GetPropertyStr(stackPointer, CSTR("type"));
            JSValue valueValue = context->GetPropertyStr(stackPointer, CSTR("value"));
            JSValue part2 = context->NewObject();
            if (JS_IsException(part2)) {
                context->FreeValue(typeValue);
                context->FreeValue(valueValue);
                context->FreeValue(stackPointer);
                goto failParts;
            }
            context->DefinePropertyValueStr(part2, CSTR("type"), typeValue, JS_PROP_C_W_E);
            context->DefinePropertyValueStr(part2, CSTR("value"), valueValue, JS_PROP_C_W_E);
            context->DefinePropertyValueStr(part2, CSTR("source"), context->NewString(CSTR("shared")), JS_PROP_C_W_E);
            context->DefinePropertyValueUint32(result, (uint32_t)(i + 1), part2, JS_PROP_C_W_E);
            context->FreeValue(stackPointer);
        }
    } else {
        for (i = 0; i < startLength; i++) {
            JSValue stackPointer = context->GetPropertyUint32(startParts, (uint32_t)i);
            JSValue typeValue = context->GetPropertyStr(stackPointer, CSTR("type"));
            JSValue valueValue = context->GetPropertyStr(stackPointer, CSTR("value"));
            JSValue part2 = context->NewObject();
            if (JS_IsException(part2)) {
                context->FreeValue(typeValue);
                context->FreeValue(valueValue);
                context->FreeValue(stackPointer);
                goto failParts;
            }
            context->DefinePropertyValueStr(part2, CSTR("type"), typeValue, JS_PROP_C_W_E);
            context->DefinePropertyValueStr(part2, CSTR("value"), valueValue, JS_PROP_C_W_E);
            context->DefinePropertyValueStr(part2, CSTR("source"), context->NewString(CSTR("startRange")), JS_PROP_C_W_E);
            context->DefinePropertyValueUint32(result, (uint32_t)i, part2, JS_PROP_C_W_E);
            context->FreeValue(stackPointer);
        }

        {
            JSValue sepPart = context->NewObject();
            const char *sep = (strstart(s->locale, "pt", NULL) || strstart(s->locale, "pt-", NULL)) ? " - " : " \u2013 ";
            if (JS_IsException(sepPart))
                goto failParts;
            context->DefinePropertyValueStr(sepPart, CSTR("type"), context->NewString(CSTR("literal")), JS_PROP_C_W_E);
            context->DefinePropertyValueStr(sepPart, CSTR("value"), context->NewString(CString::FromNul(sep, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
            context->DefinePropertyValueStr(sepPart, CSTR("source"), context->NewString(CSTR("shared")), JS_PROP_C_W_E);
            context->DefinePropertyValueUint32(result, (uint32_t)startLength, sepPart, JS_PROP_C_W_E);
        }

        for (i = 0; i < endLength; i++) {
            JSValue ep = context->GetPropertyUint32(endParts, (uint32_t)i);
            JSValue typeValue = context->GetPropertyStr(ep, CSTR("type"));
            JSValue valueValue = context->GetPropertyStr(ep, CSTR("value"));
            JSValue part2 = context->NewObject();
            if (JS_IsException(part2)) {
                context->FreeValue(typeValue);
                context->FreeValue(valueValue);
                context->FreeValue(ep);
                goto failParts;
            }
            context->DefinePropertyValueStr(part2, CSTR("type"), typeValue, JS_PROP_C_W_E);
            context->DefinePropertyValueStr(part2, CSTR("value"), valueValue, JS_PROP_C_W_E);
            context->DefinePropertyValueStr(part2, CSTR("source"), context->NewString(CSTR("endRange")), JS_PROP_C_W_E);
            context->DefinePropertyValueUint32(result, (uint32_t)(startLength + 1 + i), part2, JS_PROP_C_W_E);
            context->FreeValue(ep);
        }
    }

    context->FreeValue(startParts);
    context->FreeValue(endParts);
    context->FreeValue(unwrapped);
    return result;

failParts:
    context->FreeValue(startParts);
    context->FreeValue(endParts);
    context->FreeValue(result);
    context->FreeValue(unwrapped);
    return JS_EXCEPTION;
}

/* prototype method: resolvedOptions */
static JSValue js_numberformat_resolvedOptions(JSContext *context, JSValueConst thisValue,
                                                int argumentCount, JSValueConst *argumentValues)
{
    JSValue object;
    JSNumberFormatData *s;
    JSValue unwrapped = jsNumberformatUnwrap(context, thisValue);
    if (JS_IsException(unwrapped))
        return unwrapped;
    s = (JSNumberFormatData*)context->GetOpaque2(unwrapped, jsNumberformatClassId);
    if (!s) {
        context->FreeValue(unwrapped);
        return JS_EXCEPTION;
    }

    object = context->NewObject();
    if (JS_IsException(object)) {
        context->FreeValue(unwrapped);
        return JS_EXCEPTION;
    }

    context->DefinePropertyValueStr(object, CSTR("locale"),
                               context->NewString(CString::FromNul(s->locale, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("numberingSystem"),
                               context->NewString(jsIntlNumberingSystemToString(s->numberingSystem)), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("style"),
                               context->NewString(numberFormatStyleNames[s->style]), JS_PROP_C_W_E);

    if (s->style == NF_STYLE_CURRENCY && s->currency) {
        context->DefinePropertyValueStr(object, CSTR("currency"),
                                   context->NewString(CString::FromNul(s->currency, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
        context->DefinePropertyValueStr(object, CSTR("currencyDisplay"),
                                   context->NewString(numberFormatCurrencydisplayNames[s->currencyDisplay]), JS_PROP_C_W_E);
        context->DefinePropertyValueStr(object, CSTR("currencySign"),
                                   context->NewString(numberFormatCurrencysignNames[s->currencySign]), JS_PROP_C_W_E);
    }
    if (s->style == NF_STYLE_UNIT && s->unit) {
        context->DefinePropertyValueStr(object, CSTR("unit"),
                                   context->NewString(CString::FromNul(s->unit, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
        context->DefinePropertyValueStr(object, CSTR("unitDisplay"),
                                   context->NewString(numberFormatUnitdisplayNames[s->unitDisplay]), JS_PROP_C_W_E);
    }

    context->DefinePropertyValueStr(object, CSTR("minimumIntegerDigits"),
                               context->NewInt32(s->minimumIntegerDigits), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("minimumFractionDigits"),
                               context->NewInt32(s->minimumFractionDigits), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("maximumFractionDigits"),
                               context->NewInt32(s->maximumFractionDigits), JS_PROP_C_W_E);

    if (s->hasMinimumSignificantDigits || s->hasMaximumSignificantDigits) {
        context->DefinePropertyValueStr(object, CSTR("minimumSignificantDigits"),
                                   context->NewInt32(s->minimumSignificantDigits), JS_PROP_C_W_E);
        context->DefinePropertyValueStr(object, CSTR("maximumSignificantDigits"),
                                   context->NewInt32(s->maximumSignificantDigits), JS_PROP_C_W_E);
    }

    if (s->useGrouping == NF_GROUPING_FALSE_BOOL) {
        context->DefinePropertyValueStr(object, CSTR("useGrouping"),
                                   context->NewBool(0), JS_PROP_C_W_E);
    } else {
        context->DefinePropertyValueStr(object, CSTR("useGrouping"),
                                   context->NewString(numberFormatGroupingNames[s->useGrouping]), JS_PROP_C_W_E);
    }
    context->DefinePropertyValueStr(object, CSTR("notation"),
                               context->NewString(numberFormatNotationNames[s->notation]), JS_PROP_C_W_E);

    if (s->notation == NF_NOTATION_COMPACT) {
        context->DefinePropertyValueStr(object, CSTR("compactDisplay"),
                                   context->NewString(numberFormatCompactNames[s->compactDisplay]), JS_PROP_C_W_E);
    }

    context->DefinePropertyValueStr(object, CSTR("signDisplay"),
                               context->NewString(numberFormatSigndisplayNames[s->signDisplay]), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("roundingIncrement"),
                               context->NewInt32(s->roundingIncrement), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("roundingMode"),
                               context->NewString(numberFormatRoundingmodeNames[s->roundingMode]), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("roundingPriority"),
                               context->NewString(numberFormatRoundingpriorityNames[s->roundingPriority]), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("trailingZeroDisplay"),
                               context->NewString(numberFormatTrailingzeroNames[s->trailingZeroDisplay]), JS_PROP_C_W_E);

    context->FreeValue(unwrapped);
    return object;
}

/* static method: supportedLocalesOf */
static JSValue js_numberformat_supportedLocalesOf(JSContext *context, JSValueConst thisValue,
                                                   int argumentCount, JSValueConst *argumentValues)
{
    return js_intl_supportedLocalesOf(context, thisValue, argumentCount, argumentValues);
}

static const JSCFunctionListEntry jsNumberformatPrototypeFunctions[] = {
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Intl.NumberFormat", JS_PROP_CONFIGURABLE),
    JS_CGETSET_DEF("format", jsNumberformatGetFormat, NULL),
    JS_CFUNC_DEF("formatToParts", 1, js_numberformat_formatToParts),
    JS_CFUNC_DEF("formatRange", 2, js_numberformat_formatRange),
    JS_CFUNC_DEF("formatRangeToParts", 2, js_numberformat_formatRangeToParts),
    JS_CFUNC_DEF("resolvedOptions", 0, js_numberformat_resolvedOptions),
};

static const JSCFunctionListEntry jsNumberformatStaticFunctions[] = {
    JS_CFUNC_DEF("supportedLocalesOf", 1, js_numberformat_supportedLocalesOf),
};

int jsAddNumberformat(JSContext *context, JSValue intlObject)
{
    JS_NewClassID(&jsNumberformatClassId, context->GetRuntime()->GetRuntimePal());
    context->GetRuntime()->NewClass(jsNumberformatClassId, &jsNumberformatClass);

    JSCFunctionType ft = { .constructor_or_func_flags = jsNumberformatConstructor };
    
    if (JS_IsException(jsIntlNewConstructor(context, intlObject,
                                                JS_INTL_CTOR_NUMBERFORMAT,
                                                jsNumberformatClassId, CSTR("NumberFormat"),
                                                ft.generic, 0,
                                                JS_CFUNC_constructor_or_func_flags, 0,
                                                jsNumberformatStaticFunctions, countof(jsNumberformatStaticFunctions),
                                                jsNumberformatPrototypeFunctions, countof(jsNumberformatPrototypeFunctions))))
        return -1;

    return 0;
}

JSValue jsNumberformatFormatNumber(JSContext *context, double d, int argumentCount, JSValueConst *argumentValues)
{
    JSValue constructor, object, value, returnValue;

    constructor = context->GetContextValue(JS_INTL_CTOR_NUMBERFORMAT);
    if (JS_IsUndefined(constructor))
        return context->ThrowTypeError("NumberFormat not available");

    object = context->CallConstructor(constructor, argumentCount, argumentValues);
    context->FreeValue(constructor);
    if (JS_IsException(object))
        return object;

    {
        JSNumberFormatData *s = (JSNumberFormatData*)JS_GetOpaque(object, jsNumberformatClassId);
        if (!s) {
            context->FreeValue(object);
            return JS_EXCEPTION;
        }
        value = __JS_NewFloat64(context, d);
        returnValue = jsNumberformatFormatInternal(context, s, 1, &value);
        context->FreeValue(value);
    }
    context->FreeValue(object);
    return returnValue;
}

JSValue js_intl_number_toLocaleString(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    double d;
    if (context->ToFloat64(&d, thisValue))
        return JS_EXCEPTION;
    return jsNumberformatFormatNumber(context, d, argumentCount, argumentValues);
}

JSValue js_intl_bigint_toLocaleString(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    JSValue constructor, object, func, returnValue;

    constructor = context->GetContextValue(JS_INTL_CTOR_NUMBERFORMAT);
    if (JS_IsUndefined(constructor))
        return context->ThrowTypeError("NumberFormat not available");

    object = context->CallConstructor(constructor, argumentCount, argumentValues);
    context->FreeValue(constructor);
    if (JS_IsException(object))
        return object;

    func = context->GetPropertyStr(object, CSTR("format"));
    if (JS_IsException(func)) {
        context->FreeValue(object);
        return func;
    }

    returnValue = context->Call(func, object, 1, &thisValue);
    context->FreeValue(func);
    context->FreeValue(object);
    return returnValue;
}
