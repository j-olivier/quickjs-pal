/*
 * Tiny float64 printing and parsing library
 *
 * Copyright (c) 2024 Fabrice Bellard
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>
#include <inttypes.h>
#include <string.h>
#include "util/jsassert.h"
#include <ctype.h>
#if !defined(_MSC_VER)
#include <sys/time.h>
#endif
#include <math.h>
#include <setjmp.h>

#include "util/cutils.h"
#include "util/dtoa.h"

/* 
   TODO:
   - test n_digits=101 instead of 100
   - simplify subnormal handling
   - reduce max memory usage
   - free format: could add shortcut if exact result
   - use 64 bit limb_t when possible
   - use another algorithm for free format dtoa in base 10 (ryu ?)
*/

#define USE_POW5_TABLE
/* use fast path to print small integers in free format */
#define USE_FAST_INT

#define LIMB_LOG2_BITS 5

#define LIMB_BITS (1 << LIMB_LOG2_BITS)

typedef int32_t slimbT;
typedef uint32_t limbT;
typedef uint64_t dlimbT;

#define LIMB_DIGITS 9

#define JS_RADIX_MAX 36

#define DBIGNUM_LEN_MAX 52 /* ~ 2^(1072+53)*36^100 (dtoa) */
#define MANT_LEN_MAX 18 /* < 36^100 */

typedef intptr_t mp_size_t;

/* the represented number is sum(i, tab[i]*2^(LIMB_BITS * i)) */
typedef struct {
    int length; /* >= 1 */
    limbT tab[];
} mpbT;

static limbT mpAddUi(limbT *tab, limbT b, size_t n)
{
    size_t i;
    limbT k, a;

    k=b;
    for(i=0;i<n;i++) {
        if (k == 0)
            break;
        a = tab[i] + k;
        k = (a < k);
        tab[i] = a;
    }
    return k;
}

/* tabr[] = taba[] * b + l. Return the high carry */
static limbT mpMul1(limbT *tabr, const limbT *taba, limbT n, 
                      limbT b, limbT l)
{
    limbT i;
    dlimbT t;

    for(i = 0; i < n; i++) {
        t = (dlimbT)taba[i] * (dlimbT)b + l;
        tabr[i] = t;
        l = t >> LIMB_BITS;
    }
    return l;
}

/* WARNING: d must be >= 2^(LIMB_BITS-1) */
static inline limbT udiv1normInitialize(limbT d)
{
    limbT a0, a1;
    a1 = -d - 1;
    a0 = -1;
    return (((dlimbT)a1 << LIMB_BITS) | a0) / d;
}

/* return the quotient and the remainder in '*pr'of 'a1*2^LIMB_BITS+a0
   / d' with 0 <= a1 < d. */
static inline limbT udiv1norm(limbT *propertySlot, limbT a1, limbT a0,
                                limbT d, limbT directInv)
{
    limbT n1m, nAdj, q, r, ah;
    dlimbT a;
    n1m = ((slimbT)a0 >> (LIMB_BITS - 1));
    nAdj = a0 + (n1m & d);
    a = (dlimbT)directInv * (a1 - n1m) + nAdj;
    q = (a >> LIMB_BITS) + a1;
    /* compute a - q * r and update q so that the remainder is between
       0 and d - 1 */
    a = ((dlimbT)a1 << LIMB_BITS) | a0;
    a = a - (dlimbT)q * d - d;
    ah = a >> LIMB_BITS;
    q += 1 + ah;
    r = (limbT)a + (ah & d);
    *propertySlot = r;
    return q;
}

static limbT mpDiv1(limbT *tabr, const limbT *taba, limbT n,
                      limbT b, limbT r)
{
    slimbT i;
    dlimbT a1;
    for(i = n - 1; i >= 0; i--) {
        a1 = ((dlimbT)r << LIMB_BITS) | taba[i];
        tabr[i] = a1 / b;
        r = a1 % b;
    }
    return r;
}

/* r = (a + high*B^n) >> shift. Return the remainder r (0 <= r < 2^shift). 
   1 <= shift <= LIMB_BITS - 1 */
static limbT mpShr(limbT *tableR, const limbT *tab, mp_size_t n, 
                     int shift, limbT high)
{
    mp_size_t i;
    limbT l, a;

    assert(shift >= 1 && shift < LIMB_BITS);
    l = high;
    for(i = n - 1; i >= 0; i--) {
        a = tab[i];
        tableR[i] = (a >> shift) | (l << (LIMB_BITS - shift));
        l = a;
    }
    return l & (((limbT)1 << shift) - 1);
}

/* r = (a << shift) + low. 1 <= shift <= LIMB_BITS - 1, 0 <= low <
   2^shift. */
static limbT mpShl(limbT *tableR, const limbT *tab, mp_size_t n, 
              int shift, limbT low)
{
    mp_size_t i;
    limbT l, a;

    assert(shift >= 1 && shift < LIMB_BITS);
    l = low;
    for(i = 0; i < n; i++) {
        a = tab[i];
        tableR[i] = (a << shift) | l;
        l = (a >> (LIMB_BITS - shift)); 
    }
    return l;
}

static noInline limbT mpDiv1norm(limbT *tabr, const limbT *taba, limbT n,
                                    limbT b, limbT r, limbT bInv, int shift)
{
    slimbT i;

    if (shift != 0) {
        r = (r << shift) | mpShl(tabr, taba, n, shift, 0);
    }
    for(i = n - 1; i >= 0; i--) {
        tabr[i] = udiv1norm(&r, r, taba[i], b, bInv);
    }
    r >>= shift;
    return r;
}

static __maybe_unused void mpbDump(const char *str, const mpbT *a)
{
    int i;
    
    printf("%s= 0x", str);
    for(i = a->length - 1; i >= 0; i--) {
        printf("%08x", a->tab[i]);
        if (i != 0)
            printf("_");
    }
    printf("\n");
}

static void mpbRenorm(mpbT *r)
{
    while (r->length > 1 && r->tab[r->length - 1] == 0)
        r->length--;
}

#ifdef USE_POW5_TABLE
static const uint32_t pow5Table[17] = {
    0x00000005, 0x00000019, 0x0000007d, 0x00000271, 
    0x00000c35, 0x00003d09, 0x0001312d, 0x0005f5e1, 
    0x001dcd65, 0x009502f9, 0x02e90edd, 0x0e8d4a51, 
    0x48c27395, 0x6bcc41e9, 0x1afd498d, 0x86f26fc1, 
    0xa2bc2ec5, 
};

static const uint8_t pow5hTable[4] = {
    0x00000001, 0x00000007, 0x00000023, 0x000000b1, 
};

static const uint32_t pow5InvTable[13] = {
    0x99999999, 0x47ae147a, 0x0624dd2f, 0xa36e2eb1,
    0x4f8b588e, 0x0c6f7a0b, 0xad7f29ab, 0x5798ee23,
    0x12e0be82, 0xb7cdfd9d, 0x5fd7fe17, 0x19799812,
    0xc25c2684,
};
#endif

/* return a^b */
static uint64_t powerUi(uint32_t a, uint32_t b)
{
    int i, n_bits;
    uint64_t r;
    if (b == 0)
        return 1;
    if (b == 1)
        return a;
#ifdef USE_POW5_TABLE
    if ((a == 5 || a == 10) && b <= 17) {
        r = pow5Table[b - 1];
        if (b >= 14) {
            r |= (uint64_t)pow5hTable[b - 14] << 32;
        }
        if (a == 10)
            r <<= b;
        return r;
    }
#endif
    r = a;
    n_bits = 32 - clz32(b);
    for(i = n_bits - 2; i >= 0; i--) {
        r *= r;
        if ((b >> i) & 1)
            r *= a;
    }
    return r;
}

static uint32_t powerUiInv(uint32_t *propertySlotInv, int *pshift, uint32_t a, uint32_t b)
{
    uint32_t rInv, r;
    int shift;
#ifdef USE_POW5_TABLE
    if (a == 5 && b >= 1 && b <= 13) {
        r = pow5Table[b - 1];
        shift = clz32(r);
        r <<= shift;
        rInv = pow5InvTable[b - 1];
    } else
#endif
    {
        r = powerUi(a, b);
        shift = clz32(r);
        r <<= shift;
        rInv = udiv1normInitialize(r);
    }
    *pshift = shift;
    *propertySlotInv = rInv;
    return r;
}

enum {
    JS_RNDN, /* round to nearest, ties to even */
    JS_RNDNA, /* round to nearest, ties away from zero */
    JS_RNDZ,
};

static int mpbGetBit(const mpbT *r, int k)
{
    int l;
    
    l = (unsigned)k / LIMB_BITS;
    k = k & (LIMB_BITS - 1);
    if (l >= r->length)
        return 0;
    else
        return (r->tab[l] >> k) & 1;
}

/* compute round(r / 2^shift). 'shift' can be negative */
static void mpbShrRound(mpbT *r, int shift, int rndMode)
{
    int l, i;

    if (shift == 0)
        return;
    if (shift < 0) {
        shift = -shift;
        l = (unsigned)shift / LIMB_BITS;
        shift = shift & (LIMB_BITS - 1);
        if (shift != 0) {
            r->tab[r->length] = mpShl(r->tab, r->tab, r->length, shift, 0);
            r->length++;
            mpbRenorm(r);
        }
        if (l > 0) {
            for(i = r->length - 1; i >= 0; i--)
                r->tab[i + l] = r->tab[i];
            for(i = 0; i < l; i++)
                r->tab[i] = 0;
            r->length += l;
        }
    } else {
        limbT bit1, bit2;
        int k, addOne;
        
        switch(rndMode) {
        default:
        case JS_RNDZ:
            addOne = 0;
            break;
        case JS_RNDN:
        case JS_RNDNA:
            bit1 = mpbGetBit(r, shift - 1);
            if (bit1) {
                if (rndMode == JS_RNDNA) {
                    bit2 = 1;
                } else {
                    /* bit2 = oring of all the bits after bit1 */
                    bit2 = 0;
                    if (shift >= 2) {
                        k = shift - 1;
                        l = (unsigned)k / LIMB_BITS;
                        k = k & (LIMB_BITS - 1);
                        for(i = 0; i < minimumInt(l, r->length); i++)
                            bit2 |= r->tab[i];
                        if (l < r->length)
                            bit2 |= r->tab[l] & (((limbT)1 << k) - 1);
                    }
                }
                if (bit2) {
                    addOne = 1;
                } else {
                    /* round to even */
                    addOne = mpbGetBit(r, shift);
                }
            } else {
                addOne = 0;
            }
            break;
        }

        l = (unsigned)shift / LIMB_BITS;
        shift = shift & (LIMB_BITS - 1);
        if (l >= r->length) {
            r->length = 1;
            r->tab[0] = addOne;
        } else {
            if (l > 0) {
                r->length -= l;
                for(i = 0; i < r->length; i++)
                    r->tab[i] = r->tab[i + l];
            }
            if (shift != 0) {
                mpShr(r->tab, r->tab, r->length, shift, 0);
                mpbRenorm(r);
            }
            if (addOne) {
                limbT a;
                a = mpAddUi(r->tab, 1, r->length);
                if (a)
                    r->tab[r->length++] = a;
            }
        }
    }
}

/* return -1, 0 or 1 */
static int mpbCompare(const mpbT *a, const mpbT *b)
{
    mp_size_t i;
    if (a->length < b->length)
        return -1;
    else if (a->length > b->length)
        return 1;
    for(i = a->length - 1; i >= 0; i--) {
        if (a->tab[i] != b->tab[i]) {
            if (a->tab[i] < b->tab[i])
                return -1;
            else
                return 1;
        }
    }
    return 0;
}

static void mpbSetU64(mpbT *r, uint64_t m)
{
#if LIMB_BITS == 64
    r->tab[0] = m;
    r->length = 1;
#else
    r->tab[0] = m;
    r->tab[1] = m >> LIMB_BITS;
    if (r->tab[1] == 0)
        r->length = 1;
    else
        r->length = 2;
#endif
}

static uint64_t mpbGetU64(mpbT *r)
{
#if LIMB_BITS == 64
    return r->tab[0];
#else
    if (r->length == 1) {
        return r->tab[0];
    } else {
        return r->tab[0] | ((uint64_t)r->tab[1] << LIMB_BITS);
    }
#endif
}

/* floor_log2() = position of the first non zero bit or -1 if zero. */
static int mpbFloorLog2(mpbT *a)
{
    limbT v;
    v = a->tab[a->length - 1];
    if (v == 0)
        return -1;
    else
        return a->length * LIMB_BITS - 1 - clz32(v);
}

#define MUL_LOG2_RADIX_BASE_LOG2 24

/* round((1 << MUL_LOG2_RADIX_BASE_LOG2)/log2(i + 2)) */
static const uint32_t multiplyLog2RadixTable[JS_RADIX_MAX - 1] = {
    0x000000, 0xa1849d, 0x000000, 0x6e40d2, 
    0x6308c9, 0x5b3065, 0x000000, 0x50c24e, 
    0x4d104d, 0x4a0027, 0x4768ce, 0x452e54, 
    0x433d00, 0x418677, 0x000000, 0x3ea16b, 
    0x3d645a, 0x3c43c2, 0x3b3b9a, 0x3a4899, 
    0x39680b, 0x3897b3, 0x37d5af, 0x372069, 
    0x367686, 0x35d6df, 0x354072, 0x34b261, 
    0x342bea, 0x33ac62, 0x000000, 0x32bfd9, 
    0x3251dd, 0x31e8d6, 0x318465,
};

/* return floor(a / log2(radix)) for -2048 <= a <= 2047 */
static int multiplyLog2Radix(int a, int radix)
{
    int radixBits, mult;

    if ((radix & (radix - 1)) == 0) {
        /* if the radix is a power of two better to do it exactly */
        radixBits = 31 - clz32(radix);
        if (a < 0)
            a -= radixBits - 1;
        return a / radixBits;
    } else {
        mult = multiplyLog2RadixTable[radix - 2];
        return ((int64_t)a * mult) >> MUL_LOG2_RADIX_BASE_LOG2;
    }
}

#if 0
static void buildMultiplyLog2RadixTable(void)
{
    int base, radix, mult, col, baseLog2;

    baseLog2 = 24;
    base = 1 << baseLog2;
    col = 0;
    for(radix = 2; radix <= 36; radix++) {
        if ((radix & (radix - 1)) == 0)
            mult = 0;
        else
            mult = lrint((double)base / log2(radix));
        printf("0x%06x, ", mult);
        if (++col == 4) {
            printf("\n");
            col = 0;
        }
    }
    printf("\n");
}

static void multiplyLog2RadixTest(void)
{
    int radix, i, ref, r;
    
    for(radix = 2; radix <= 36; radix++) {
        for(i = -2048; i <= 2047; i++) {
            ref = (int)floor((double)i / log2(radix));
            r = multiplyLog2Radix(i, radix);
            if (ref != r) {
                printf("ERROR: radix=%d i=%d r=%d ref=%d\n",
                       radix, i, r, ref);
                exit(1);
            }
        }
    }
    if (0)
        buildMultiplyLog2RadixTable();
}
#endif

static void u32toaLength(char *buffer, uint32_t n, size_t length)
{
    int digit, i;
    for(i = length - 1; i >= 0; i--) {
        digit = n % 10;
        n = n / 10;
        buffer[i] = digit + '0';
    }
}

/* for power of 2 radixes. len >= 1 */
static void u64toaBinLength(char *buffer, uint64_t n, unsigned int radixBits, int length)
{
    int digit, i;
    unsigned int mask;

    mask = (1 << radixBits) - 1;
    for(i = length - 1; i >= 0; i--) {
        digit = n & mask;
        n >>= radixBits;
        if (digit < 10)
            digit += '0';
        else
            digit += 'a' - 10;
        buffer[i] = digit;
    }
}

/* len >= 1. 2 <= radix <= 36 */
static void limbToA(char *buffer, limbT n, unsigned int radix, int length)
{
    int digit, i;

    if (radix == 10) {
        /* specific case with constant divisor */
#if LIMB_BITS == 32
        u32toaLength(buffer, n, length);
#else
        /* XXX: optimize */
        for(i = length - 1; i >= 0; i--) {
            digit = (limbT)n % 10;
            n = (limbT)n / 10;
            buffer[i] = digit + '0';
        }
#endif
    } else {
        for(i = length - 1; i >= 0; i--) {
            digit = (limbT)n % radix;
            n = (limbT)n / radix;
            if (digit < 10)
                digit += '0';
            else
                digit += 'a' - 10;
            buffer[i] = digit;
        }
    }
}

size_t u32toa(char *buffer, uint32_t n)
{
    char buf1[10], *q;
    size_t length;
    
    q = buf1 + sizeof(buf1);
    do {
        *--q = n % 10 + '0';
        n /= 10;
    } while (n != 0);
    length = buf1 + sizeof(buf1) - q;
    memcpy(buffer, q, length);
    return length;
}

size_t i32toa(char *buffer, int32_t n)
{
    if (n >= 0) {
        return u32toa(buffer, n);
    } else {
        buffer[0] = '-';
        return u32toa(buffer + 1, -(uint32_t)n) + 1;
    }
}

#ifdef USE_FAST_INT
size_t u64toa(char *buffer, uint64_t n)
{
    if (n < 0x100000000) {
        return u32toa(buffer, n);
    } else {
        uint64_t n1;
        char *q = buffer;
        uint32_t n2;
        
        n1 = n / 1000000000;
        n %= 1000000000;
        if (n1 >= 0x100000000) {
            n2 = n1 / 1000000000;
            n1 = n1 % 1000000000;
            /* at most two digits */
            if (n2 >= 10) {
                *q++ = n2 / 10 + '0';
                n2 %= 10;
            }
            *q++ = n2 + '0';
            u32toaLength(q, n1, 9);
            q += 9;
        } else {
            q += u32toa(q, n1);
        }
        u32toaLength(q, n, 9);
        q += 9;
        return q - buffer;
    }
}

size_t i64toa(char *buffer, int64_t n)
{
    if (n >= 0) {
        return u64toa(buffer, n);
    } else {
        buffer[0] = '-';
        return u64toa(buffer + 1, -(uint64_t)n) + 1;
    }
}

/* XXX: only tested for 1 <= n < 2^53 */
size_t u64toaRadix(char *buffer, uint64_t n, unsigned int radix)
{
    int radixBits, l;
    if (likely(radix == 10))
        return u64toa(buffer, n);
    if ((radix & (radix - 1)) == 0) {
        radixBits = 31 - clz32(radix);
        if (n == 0)
            l = 1;
        else
            l = (64 - clz64(n) + radixBits - 1) / radixBits;
        u64toaBinLength(buffer, n, radixBits, l);
        return l;
    } else {
        char buf1[41], *q; /* maximum length for radix = 3 */
        size_t length;
        int digit;
        q = buf1 + sizeof(buf1);
        do {
            digit = n % radix;
            n /= radix;
            if (digit < 10)
                digit += '0';
            else
                digit += 'a' - 10;
            *--q = digit;
        } while (n != 0);
        length = buf1 + sizeof(buf1) - q;
        memcpy(buffer, q, length);
        return length;
    }
}

size_t i64toaRadix(char *buffer, int64_t n, unsigned int radix)
{
    if (n >= 0) {
        return u64toaRadix(buffer, n, radix);
    } else {
        buffer[0] = '-';
        return u64toaRadix(buffer + 1, -(uint64_t)n, radix) + 1;
    }
}
#endif /* USE_FAST_INT */

static const uint8_t digitsPerLimbTable[JS_RADIX_MAX - 1] = {
#if LIMB_BITS == 32
32,20,16,13,12,11,10,10, 9, 9, 8, 8, 8, 8, 8, 7, 7, 7, 7, 7, 7, 7, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
#else
64,40,32,27,24,22,21,20,19,18,17,17,16,16,16,15,15,15,14,14,14,14,13,13,13,13,13,13,13,12,12,12,12,12,12,
#endif
};

static const uint32_t radixBaseTable[JS_RADIX_MAX - 1] = {
 0x00000000, 0xcfd41b91, 0x00000000, 0x48c27395,
 0x81bf1000, 0x75db9c97, 0x40000000, 0xcfd41b91,
 0x3b9aca00, 0x8c8b6d2b, 0x19a10000, 0x309f1021,
 0x57f6c100, 0x98c29b81, 0x00000000, 0x18754571,
 0x247dbc80, 0x3547667b, 0x4c4b4000, 0x6b5a6e1d,
 0x94ace180, 0xcaf18367, 0x0b640000, 0x0e8d4a51,
 0x1269ae40, 0x17179149, 0x1cb91000, 0x23744899,
 0x2b73a840, 0x34e63b41, 0x40000000, 0x4cfa3cc1,
 0x5c13d840, 0x6d91b519, 0x81bf1000,
};

/* XXX: remove the table ? */
static uint8_t dtoaMaximumDigitsTable[JS_RADIX_MAX - 1] = {
    54, 35, 28, 24, 22, 20, 19, 18, 17, 17, 16, 16, 15, 15, 15, 14, 14, 14, 14, 14, 13, 13, 13, 13, 13, 13, 13, 12, 12, 12, 12, 12, 12, 12, 12,
};

/* we limit the maximum number of significant digits for atod to about
   128 bits of precision for non power of two bases. The only
   requirement for Javascript is at least 20 digits in base 10. For
   power of two bases, we do an exact rounding in all the cases. */
static uint8_t atodMaximumDigitsTable[JS_RADIX_MAX - 1] = {
     64, 80, 32, 55, 49, 45, 21, 40, 38, 37, 35, 34, 33, 32, 16, 31, 30, 30, 29, 29, 28, 28, 27, 27, 27, 26, 26, 26, 26, 25, 12, 25, 25, 24, 24,
};

/* if abs(d) >= B^max_exponent, it is an overflow */
static const int16_t max_exponent[JS_RADIX_MAX - 1] = {
 1024,   647,   512,   442,   397,   365,   342,   324, 
  309,   297,   286,   277,   269,   263,   256,   251, 
  246,   242,   237,   234,   230,   227,   224,   221, 
  218,   216,   214,   211,   209,   207,   205,   203, 
  202,   200,   199, 
};

/* if abs(d) <= B^min_exponent, it is an underflow */
static const int16_t min_exponent[JS_RADIX_MAX - 1] = {
-1075,  -679,  -538,  -463,  -416,  -383,  -359,  -340, 
 -324,  -311,  -300,  -291,  -283,  -276,  -269,  -263, 
 -258,  -254,  -249,  -245,  -242,  -238,  -235,  -232, 
 -229,  -227,  -224,  -222,  -220,  -217,  -215,  -214, 
 -212,  -210,  -208, 
};

#if 0
void buildTables(void)
{
    int r, j, radix, n, col, i;
    
    /* radix_base_table */
    for(radix = 2; radix <= 36; radix++) {
        r = 1;
        for(j = 0; j < digitsPerLimbTable[radix - 2]; j++) {
            r *= radix;
        }
        printf(" 0x%08x,", r);
        if ((radix % 4) == 1)
            printf("\n");
    }
    printf("\n");

    /* dtoa_max_digits_table */
    for(radix = 2; radix <= 36; radix++) {
        /* Note: over estimated when the radix is a power of two */
        printf(" %d,", 1 + (int)ceil(53.0 / log2(radix)));
    }
    printf("\n");

    /* atod_max_digits_table */
    for(radix = 2; radix <= 36; radix++) {
        if ((radix & (radix - 1)) == 0) {
            /* 64 bits is more than enough */
            n = (int)floor(64.0 / log2(radix));
        } else {
            n = (int)floor(128.0 / log2(radix));
        }
        printf(" %d,", n);
    }
    printf("\n");

    printf("static const int16_t max_exponent[JS_RADIX_MAX - 1] = {\n");
    col = 0;
    for(radix = 2; radix <= 36; radix++) {
        printf("%5d, ", (int)ceil(1024 / log2(radix)));
        if (++col == 8) {
            col = 0;
            printf("\n");
        }
    }
    printf("\n};\n\n");

    printf("static const int16_t min_exponent[JS_RADIX_MAX - 1] = {\n");
    col = 0; 
    for(radix = 2; radix <= 36; radix++) {
        printf("%5d, ", (int)floor(-1075 / log2(radix)));
        if (++col == 8) {
            col = 0;
            printf("\n");
        }
    }
    printf("\n};\n\n");

    printf("static const uint32_t pow5_table[16] = {\n");
    col = 0; 
    for(i = 2; i <= 17; i++) {
        r = 1;
        for(j = 0; j < i; j++) {
            r *= 5;
        }
        printf("0x%08x, ", r);
        if (++col == 4) {
            col = 0;
            printf("\n");
        }
    }
    printf("\n};\n\n");

    /* high part */
    printf("static const uint8_t pow5h_table[4] = {\n");
    col = 0; 
    for(i = 14; i <= 17; i++) {
        uint64_t r1;
        r1 = 1;
        for(j = 0; j < i; j++) {
            r1 *= 5;
        }
        printf("0x%08x, ", (uint32_t)(r1 >> 32));
        if (++col == 4) {
            col = 0;
            printf("\n");
        }
    }
    printf("\n};\n\n");
}
#endif

/* n_digits >= 1. 0 <= dot_pos <= n_digits. If dot_pos == n_digits,
   the dot is not displayed. 'a' is modified. */
static int outputDigits(char *buffer,
                         mpbT *a, int radix, int nDigits1,
                         int dotPosition)
{
    int nDigits, digitsPerLimb, radixBits, n, length;

    nDigits = nDigits1;
    if ((radix & (radix - 1)) == 0) {
        /* radix = 2^radix_bits */
        radixBits = 31 - clz32(radix);
    } else {
        radixBits = 0;
    }
    digitsPerLimb = digitsPerLimbTable[radix - 2];
    if (radixBits != 0) {
        for(;;) {
            n = minimumInt(nDigits, digitsPerLimb);
            nDigits -= n;
            u64toaBinLength(buffer + nDigits, a->tab[0], radixBits, n);
            if (nDigits == 0)
                break;
            mpbShrRound(a, digitsPerLimb * radixBits, JS_RNDZ);
        }
    } else {
        limbT r;
        while (nDigits != 0) {
            n = minimumInt(nDigits, digitsPerLimb);
            nDigits -= n;
            r = mpDiv1(a->tab, a->tab, a->length, radixBaseTable[radix - 2], 0);
            mpbRenorm(a);
            limbToA(buffer + nDigits, r, radix, n);
        }
    }

    /* add the dot */
    length = nDigits1;
    if (dotPosition != nDigits1) {
        memmove(buffer + dotPosition + 1, buffer + dotPosition, nDigits1 - dotPosition);
        buffer[dotPosition] = '.';
        length++;
    }
    return length;
}

/* return (a, e_offset) such that a = a * (radix1*2^radix_shift)^f *
   2^-e_offset. 'f' can be negative. */
static int multiplyPower(mpbT *a, int radix1, int radixShift, int f, BOOL is_int, int e)
{
    int eOffset, d, n, n0;

    eOffset = -f * radixShift;
    if (radix1 != 1) {
        d = digitsPerLimbTable[radix1 - 2];
        if (f >= 0) {
            limbT h, b;
            
            b = 0;
            n0 = 0;
            while (f != 0) {
                n = minimumInt(f, d);
                if (n != n0) {
                    b = powerUi(radix1, n);
                    n0 = n;
                }
                h = mpMul1(a->tab, a->tab, a->length, b, 0);
                if (h != 0) {
                    a->tab[a->length++] = h;
                }
                f -= n;
            }
        } else {
            int extraBits, l, shift;
            limbT r, rem, b, bInv;
            
            f = -f;
            l = (f + d - 1) / d; /* high bound for the number of limbs (XXX: make it better) */
            eOffset += l * LIMB_BITS;
            if (!is_int) {
                /* at least 'e' bits are needed in the final result for rounding */
                extraBits = maximumInt(e - mpbFloorLog2(a), 0);
            } else {
                /* at least two extra bits are needed in the final result
                   for rounding */
                extraBits = maximumInt(2 + e - eOffset, 0);
            }
            eOffset += extraBits;
            mpbShrRound(a, -(l * LIMB_BITS + extraBits), JS_RNDZ);
            
            b = 0;
            bInv = 0;
            shift = 0;
            n0 = 0;
            rem = 0;
            while (f != 0) {
                n = minimumInt(f, d);
                if (n != n0) {
                    b = powerUiInv(&bInv, &shift, radix1, n);
                    n0 = n;
                }
                r = mpDiv1norm(a->tab, a->tab, a->length, b, 0, bInv, shift);
                rem |= r;
                mpbRenorm(a);
                f -= n;
            }
            /* if the remainder is non zero, use it for rounding */
            a->tab[0] |= (rem != 0);
        }
    }
    return eOffset;
}

/* tmp1 = round(m*2^e*radix^f). 'tmp0' is a temporary storage */
static void multiplyPowerRound(mpbT *tmp1, uint64_t m, int e, int radix1, int radixShift, int f,
                          int rndMode)
{
    int eOffset;

    mpbSetU64(tmp1, m);
    eOffset = multiplyPower(tmp1, radix1, radixShift, f, TRUE, e);
    mpbShrRound(tmp1, -e + eOffset, rndMode);
}

/* return round(a*2^e_offset) rounded as a float64. 'a' is modified */
static uint64_t roundToDirect(int *pe, mpbT *a, int eOffset, int rndMode)
{
    int e;
    uint64_t m;

    if (a->tab[0] == 0 && a->length == 1) {
        /* zero result */
        m = 0;
        e = 0; /* don't care */
    } else {
        int prec, prec1, eMinimum;
        e = mpbFloorLog2(a) + 1 - eOffset;
        prec1 = 53;
        eMinimum = -1021;
        if (e < eMinimum) {
            /* subnormal result or zero */
            prec = prec1 - (eMinimum - e);
        } else {
            prec = prec1;
        }
        mpbShrRound(a, e + eOffset - prec, rndMode);
        m = mpbGetU64(a);
        m <<= (53 - prec);
        /* mantissa overflow due to rounding */
        if (m >= (uint64_t)1 << 53) {
            m >>= 1;
            e++;
        }
    }
    *pe = e;
    return m;
}

/* return (m, e) such that m*2^(e-53) = round(a * radix^f) with 2^52
   <= m < 2^53 or m = 0.
   'a' is modified. */
static uint64_t multiplyPowerRoundToDirect(int *pe, mpbT *a,
                                   int radix1, int radixShift, int f, int rndMode)
{
    int eOffset;

    eOffset = multiplyPower(a, radix1, radixShift, f, FALSE, 55);
    return roundToDirect(pe, a, eOffset, rndMode);
}

#ifdef JS_DTOA_DUMP_STATS
static int outLengthCount[17];

void jsDtoaDumpStats(void)
{
    int i, sum;
    sum = 0;
    for(i = 0; i < 17; i++)
        sum += outLengthCount[i];
    for(i = 0; i < 17; i++) {
        printf("%2d %8d %5.2f%%\n",
               i + 1, outLengthCount[i], (double)outLengthCount[i] / sum * 100);
    }
}
#endif

/* return a maximum bound of the string length. The bound depends on
   'd' only if format = JS_DTOA_FORMAT_FRAC or if JS_DTOA_EXP_DISABLED
   is enabled. */
int jsDtoaMaximumLength(double d, int radix, int nDigits, int flags)
{
    int format = flags & JS_DTOA_FORMAT_MASK;
    int n, e;
    uint64_t a;

    if (format != JS_DTOA_FORMAT_FRAC) {
        if (format == JS_DTOA_FORMAT_FREE) {
            n = dtoaMaximumDigitsTable[radix - 2];
        } else {
            n = nDigits;
        }
        if ((flags & JS_DTOA_EXP_MASK) == JS_DTOA_EXP_DISABLED) {
            /* no exponential */
            a = float64AsUint64(d);
            e = (a >> 52) & 0x7ff;
            if (e == 0x7ff) {
                /* NaN, Infinity */
                n = 0;
            } else {
                e -= 1023;
                /* XXX: adjust */
                n += 10 + abs(multiplyLog2Radix(e - 1, radix));
            }
        } else {
            /* extra: sign, 1 dot and exponent "e-1000" */
            n += 1 + 1 + 6;
        }
    } else {
        a = float64AsUint64(d);
        e = (a >> 52) & 0x7ff;
        if (e == 0x7ff) {
            /* NaN, Infinity */
            n = 0;
        } else {
            /* high bound for the integer part */
            e -= 1023;
            /* x < 2^(e + 1) */
            if (e < 0) {
                n = 1;
            } else {
                n = 2 + multiplyLog2Radix(e - 1, radix);
            }
            /* sign, extra digit, 1 dot */
            n += 1 + 1 + 1 + nDigits;
        }
    }
    return maximumInt(n, 9); /* also include NaN and [-]Infinity */
}

#if defined(__SANITIZE_ADDRESS__) && 0
static void *dtoaMalloc(uint64_t **pptr, size_t size)
{
    return malloc(size);
}
static void dtoaFree(void *pointer)
{
    free(pointer);
}
#else
static void *dtoaMalloc(uint64_t **pptr, size_t size)
{
    void *returnValue;
    returnValue = *pptr;
    *pptr += (size + 7) / 8;
    return returnValue;
}

static void dtoaFree(void *pointer)
{
}
#endif

/* return the length */
int jsDtoa(char *buffer, double d, int radix, int nDigits, int flags,
            JSDTOATempMem *temporaryMemory)
{
    uint64_t a, m, *mptr = temporaryMemory->memory;
    int e, sgn, l, E, P, i, E_max, radix1, radixShift;
    char *q;
    mpbT *tmp1, *mantMaximum;
    int format = flags & JS_DTOA_FORMAT_MASK;

    tmp1 = (mpbT*)dtoaMalloc(&mptr, sizeof(mpbT) + sizeof(limbT) * DBIGNUM_LEN_MAX);
    mantMaximum = (mpbT*)dtoaMalloc(&mptr, sizeof(mpbT) + sizeof(limbT) * MANT_LEN_MAX);
    assert((mptr - temporaryMemory->memory) <= sizeof(JSDTOATempMem) / sizeof(mptr[0]));

    radixShift = ctz32(radix);
    radix1 = radix >> radixShift;
    a = float64AsUint64(d);
    sgn = a >> 63;
    e = (a >> 52) & 0x7ff;
    m = a & (((uint64_t)1 << 52) - 1);
    q = buffer;
    if (e == 0x7ff) {
        if (m == 0) {
            if (sgn)
                *q++ = '-';
            memcpy(q, "Infinity", 8);
            q += 8;
        } else {
            memcpy(q, "NaN", 3);
            q += 3;
        }
        goto done;
    } else if (e == 0) {
        if (m == 0) {
            tmp1->length = 1;
            tmp1->tab[0] = 0;
            E = 1;
            if (format == JS_DTOA_FORMAT_FREE)
                P = 1;
            else if (format == JS_DTOA_FORMAT_FRAC)
                P = nDigits + 1;
            else
                P = nDigits;
            /* "-0" is displayed as "0" if JS_DTOA_MINUS_ZERO is not present */
            if (sgn && (flags & JS_DTOA_MINUS_ZERO))
                *q++ = '-';
            goto output;
        }
        /* denormal number: convert to a normal number */
        l = clz64(m) - 11;
        e -= l - 1;
        m <<= l;
    } else {
        m |= (uint64_t)1 << 52;
    }
    if (sgn)
        *q++ = '-';
    /* remove the bias */
    e -= 1022;
    /* d = 2^(e-53)*m */
    //    printf("m=0x%016" PRIx64 " e=%d\n", m, e);
#ifdef USE_FAST_INT
    if (format == JS_DTOA_FORMAT_FREE &&
        e >= 1 && e <= 53 &&
        (m & (((uint64_t)1 << (53 - e)) - 1)) == 0 &&
        (flags & JS_DTOA_EXP_MASK) != JS_DTOA_EXP_ENABLED) {
        m >>= 53 - e;
        /* 'm' is never zero */
        q += u64toaRadix(q, m, radix);
        goto done;
    }
#endif
    
    /* this choice of E implies F=round(x*B^(P-E) is such as: 
       B^(P-1) <= F < 2.B^P. */
    E = 1 + multiplyLog2Radix(e - 1, radix);
    
    if (format == JS_DTOA_FORMAT_FREE) {
        int P_max, E0, e1, E_found, P_found;
        uint64_t m1, mantFound, mant, mantMax1;
        /* P_max is guarranteed to work by construction */
        P_max = dtoaMaximumDigitsTable[radix - 2];
        E0 = E;
        E_found = 0;
        P_found = 0;
        mantFound = 0;
        /* find the minimum number of digits by successive tries */
        P = P_max; /* P_max is guarateed to work */
        for(;;) {
            /* mant_max always fits on 64 bits */
            mantMax1 = powerUi(radix, P);
            /* compute the mantissa in base B */
            E = E0;
            for(;;) {
                /* XXX: add inexact flag */
                multiplyPowerRound(tmp1, m, e - 53, radix1, radixShift, P - E, JS_RNDN);
                mant = mpbGetU64(tmp1);
                if (mant < mantMax1)
                    break;
                E++; /* at most one iteration is possible */
            }
            /* remove useless trailing zero digits */
            while ((mant % radix) == 0) {
                mant /= radix;
                P--;
            }
            /* garanteed to work for P = P_max */
            if (P_found == 0)
                goto precFound;
            /* convert back to base 2 */
            mpbSetU64(tmp1, mant);
            m1 = multiplyPowerRoundToDirect(&e1, tmp1, radix1, radixShift, E - P, JS_RNDN);
            //            printf("P=%2d: m=0x%016" PRIx64 " e=%d m1=0x%016" PRIx64 " e1=%d\n", P, m, e, m1, e1);
            /* Note: (m, e) is never zero here, so the exponent for m1
               = 0 does not matter */
            if (m1 == m && e1 == e) {
            precFound:
                P_found = P;
                E_found = E;
                mantFound = mant;
                if (P == 1)
                    break;
                P--; /* try lower exponent */
            } else {
                break;
            }
        }
        P = P_found;
        E = E_found;
        mpbSetU64(tmp1, mantFound);
#ifdef JS_DTOA_DUMP_STATS
        if (radix == 10) {
            outLengthCount[P - 1]++;
        }
#endif        
    } else if (format == JS_DTOA_FORMAT_FRAC) {
        int length;

        assert(nDigits >= 0 && nDigits <= JS_DTOA_MAX_DIGITS);
        /* P = max_int(E, 1) + n_digits; */
        /* frac is rounded using RNDNA */
        multiplyPowerRound(tmp1, m, e - 53, radix1, radixShift, nDigits, JS_RNDNA);

        /* we add one extra digit on the left and remove it if needed
           to avoid testing if the result is < radix^P */
        length = outputDigits(q, tmp1, radix, maximumInt(E + 1, 1) + nDigits,
                            maximumInt(E + 1, 1));
        if (q[0] == '0' && length >= 2 && q[1] != '.') {
            length--;
            memmove(q, q + 1, length);
        }
        q += length;
        goto done;
    } else {
        int powerShift;
        assert(nDigits >= 1 && nDigits <= JS_DTOA_MAX_DIGITS);
        P = nDigits;
        /* mant_max = radix^P */
        mantMaximum->length = 1;
        mantMaximum->tab[0] = 1;
        powerShift = multiplyPower(mantMaximum, radix1, radixShift, P, FALSE, 0);
        mpbShrRound(mantMaximum, powerShift, JS_RNDZ);
        
        for(;;) {
            /* fixed and frac are rounded using RNDNA */
            multiplyPowerRound(tmp1, m, e - 53, radix1, radixShift, P - E, JS_RNDNA);
            if (mpbCompare(tmp1, mantMaximum) < 0)
                break;
            E++; /* at most one iteration is possible */
        }
    }
 output:
    if (format == JS_DTOA_FORMAT_FIXED)
        E_max = nDigits;
    else
        E_max = dtoaMaximumDigitsTable[radix - 2] + 4;
    if ((flags & JS_DTOA_EXP_MASK) == JS_DTOA_EXP_ENABLED ||
        ((flags & JS_DTOA_EXP_MASK) == JS_DTOA_EXP_AUTO && (E <= -6 || E > E_max))) {
        q += outputDigits(q, tmp1, radix, P, 1);
        E--;
        if (radix == 10) {
            *q++ = 'e';
        } else if (radix1 == 1 && radixShift <= 4) {
            E *= radixShift;
            *q++ = 'p';
        } else {
            *q++ = '@';
        }
        if (E < 0) {
            *q++ = '-';
            E = -E;
        } else {
            *q++ = '+';
        }
        q += u32toa(q, E);
    } else if (E <= 0) {
        *q++ = '0';
        *q++ = '.';
        for(i = 0; i < -E; i++)
            *q++ = '0';
        q += outputDigits(q, tmp1, radix, P, P);
    } else {
        q += outputDigits(q, tmp1, radix, P, minimumInt(P, E));
        for(i = 0; i < E - P; i++)
            *q++ = '0';
    }
 done:
    *q = '\0';
    dtoaFree(mantMaximum);
    dtoaFree(tmp1);
    return q - buffer;
}

static inline int toDigit(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    else if (c >= 'A' && c <= 'Z')
        return c - 'A' + 10;
    else if (c >= 'a' && c <= 'z')
        return c - 'a' + 10;
    else
        return 36;
}

/* r = r * radix_base + a. radix_base = 0 means radix_base = 2^32 */
static void mpbMul1Base(mpbT *r, limbT radixBase, limbT a)
{
    int i;
    if (r->tab[0] == 0 && r->length == 1) {
        r->tab[0] = a;
    } else {
        if (radixBase == 0) {
            for(i = r->length; i >= 0; i--) {
                r->tab[i + 1] = r->tab[i];
            }
            r->tab[0] = a;
        } else {
            r->tab[r->length] = mpMul1(r->tab, r->tab, r->length,
                                     radixBase, a);
        }
        r->length++;
        mpbRenorm(r);
    }
}

/* XXX: add fast path for small integers */
double jsAtod(const char *str, const char **pnext, int radix, int flags,
               JSATODTempMem *temporaryMemory)
{
    uint64_t *mptr = temporaryMemory->memory;
    const char *p, *pStart;
    limbT currentLimb, radixBase, extraDigits;
    int is_neg, digitCount, limbDigitCount, digitsPerLimb, sep, radix1, radixShift;
    int radixBits, expn, e, maximumDigits, expnOffset, dotPosition, signaturePosition, position;
    mpbT *tmp0;
    double dval;
    BOOL isBinExp, is_zero, expnOverflow;
    uint64_t m, a;

    tmp0 = (mpbT*)dtoaMalloc(&mptr, sizeof(mpbT) + sizeof(limbT) * DBIGNUM_LEN_MAX);
    assert((mptr - temporaryMemory->memory) <= sizeof(JSATODTempMem) / sizeof(mptr[0]));
    /* optional separator between digits */
    sep = (flags & JS_ATOD_ACCEPT_UNDERSCORES) ? '_' : 256;

    p = str;
    is_neg = 0;
    if (p[0] == '+') {
        p++;
        pStart = p;
    } else if (p[0] == '-') {
        is_neg = 1;
        p++;
        pStart = p;
    } else {
        pStart = p;
    }
    
    if (p[0] == '0') {
        if ((p[1] == 'x' || p[1] == 'X') &&
            (radix == 0 || radix == 16)) {
            p += 2;
            radix = 16;
        } else if ((p[1] == 'o' || p[1] == 'O') &&
                   radix == 0 && (flags & JS_ATOD_ACCEPT_BIN_OCT)) {
            p += 2;
            radix = 8;
        } else if ((p[1] == 'b' || p[1] == 'B') &&
                   radix == 0 && (flags & JS_ATOD_ACCEPT_BIN_OCT)) {
            p += 2;
            radix = 2;
        } else if ((p[1] >= '0' && p[1] <= '9') &&
                   radix == 0 && (flags & JS_ATOD_ACCEPT_LEGACY_OCTAL)) {
            int i;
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
        if (!(flags & JS_ATOD_INT_ONLY) && strstart(p, "Infinity", &p))
            goto overflow;
    }
    if (radix == 0)
        radix = 10;

    currentLimb = 0;
    expnOffset = 0;
    digitCount = 0;
    limbDigitCount = 0;
    maximumDigits = atodMaximumDigitsTable[radix - 2];
    digitsPerLimb = digitsPerLimbTable[radix - 2];
    radixBase = radixBaseTable[radix - 2];
    radixShift = ctz32(radix);
    radix1 = radix >> radixShift;
    if (radix1 == 1) {
        /* radix = 2^radix_bits */
        radixBits = radixShift;
    } else {
        radixBits = 0;
    }
    tmp0->length = 1;
    tmp0->tab[0] = 0;
    extraDigits = 0;
    position = 0;
    dotPosition = -1;
    /* skip leading zeros */
    for(;;) {
        if (*p == '.' && (p > pStart || toDigit(p[1]) < radix) &&
            !(flags & JS_ATOD_INT_ONLY)) {
            if (*p == sep)
                goto fail;
            if (dotPosition >= 0)
                break;
            dotPosition = position;
            p++;
        }
        if (*p == sep && p > pStart && p[1] == '0')
            p++;
        if (*p != '0')
            break;
        p++;
        position++;
    }
    
    signaturePosition = position;
    for(;;) {
        limbT c;
        if (*p == '.' && (p > pStart || toDigit(p[1]) < radix) &&
            !(flags & JS_ATOD_INT_ONLY)) {
            if (*p == sep)
                goto fail;
            if (dotPosition >= 0)
                break;
            dotPosition = position;
            p++;
        }
        if (*p == sep && p > pStart && toDigit(p[1]) < radix)
            p++;
        c = toDigit(*p);
        if (c >= radix)
            break;
        p++;
        position++;
        if (digitCount < maximumDigits) {
            /* XXX: could be faster when radix_bits != 0 */
            currentLimb = currentLimb * radix + c;
            limbDigitCount++;
            if (limbDigitCount == digitsPerLimb) {
                mpbMul1Base(tmp0, radixBase, currentLimb);
                currentLimb = 0;
                limbDigitCount = 0;
            }
            digitCount++;
        } else {
            extraDigits |= c;
        }
    }
    if (limbDigitCount != 0) {
        mpbMul1Base(tmp0, powerUi(radix, limbDigitCount), currentLimb);
    }
    if (digitCount == 0) {
        is_zero = TRUE;
        expnOffset = 0;
    } else {
        is_zero = FALSE;
        if (dotPosition < 0)
            dotPosition = position;
        expnOffset = signaturePosition + digitCount - dotPosition;
    }
    
    /* Use the extra digits for rounding if the base is a power of
       two. Otherwise they are just truncated. */
    if (radixBits != 0 && extraDigits != 0) {
        tmp0->tab[0] |= 1;
    }
    
    /* parse the exponent, if any */
    expn = 0;
    expnOverflow = FALSE;
    isBinExp = FALSE;
    if (!(flags & JS_ATOD_INT_ONLY) &&
        ((radix == 10 && (*p == 'e' || *p == 'E')) ||
         (radix != 10 && (*p == '@' ||
                          (radixBits >= 1 && radixBits <= 4 && (*p == 'p' || *p == 'P'))))) &&
        p > pStart) {
        BOOL expIsNegative;
        int c;
        isBinExp = (*p == 'p' || *p == 'P');
        p++;
        expIsNegative = 0;
        if (*p == '+') {
            p++;
        } else if (*p == '-') {
            expIsNegative = 1;
            p++;
        }
        c = toDigit(*p);
        if (c >= 10)
            goto fail; /* XXX: could stop before the exponent part */
        expn = c;
        p++;
        for(;;) {
            if (*p == sep && toDigit(p[1]) < 10)
                p++;
            c = toDigit(*p);
            if (c >= 10)
                break;
            if (!expnOverflow) {
                if (unlikely(expn > ((INT32_MAX - 2 - 9) / 10))) {
                    expnOverflow = TRUE;
                } else {
                    expn = expn * 10 + c;
                }
            }
            p++;
        }
        if (expIsNegative)
            expn = -expn;
        /* if zero result, the exponent can be arbitrarily large */
        if (!is_zero && expnOverflow) {
            if (expIsNegative)
                a = 0;
            else
                a = (uint64_t)0x7ff << 52; /* infinity */
            goto done;
        }
    }

    if (p == pStart)
        goto fail;

    if (is_zero) {
        a = 0;
    } else {
        int expn1;
        if (radixBits != 0) {
            if (!isBinExp)
                expn *= radixBits;
            expn -= expnOffset * radixBits;
            expn1 = expn + digitCount * radixBits;
            if (expn1 >= 1024 + radixBits)
                goto overflow;
            else if (expn1 <= -1075)
                goto underflow;
            m = roundToDirect(&e, tmp0, -expn, JS_RNDN);
        } else {
            expn -= expnOffset;
            expn1 = expn + digitCount;
            if (expn1 >= max_exponent[radix - 2] + 1)
                goto overflow;
            else if (expn1 <= min_exponent[radix - 2])
                goto underflow;
            m = multiplyPowerRoundToDirect(&e, tmp0, radix1, radixShift, expn, JS_RNDN);
        }
        if (m == 0) {
        underflow:
            a = 0;
        } else if (e > 1024) {
        overflow:
            /* overflow */
            a = (uint64_t)0x7ff << 52;
        } else if (e < -1073) {
            /* underflow */
            /* XXX: check rounding */
            a = 0;
        } else if (e < -1021) {
            /* subnormal */
            a = m >> (-e - 1021);
        } else {
            a = ((uint64_t)(e + 1022) << 52) | (m & (((uint64_t)1 << 52) - 1));
        }
    }
 done:
    a |= (uint64_t)is_neg << 63;
    dval = uint64AsFloat64(a);
 done1:
    if (pnext)
        *pnext = p;
    dtoaFree(tmp0);
    return dval;
 fail:
    dval = NAN;
    goto done1;
}
