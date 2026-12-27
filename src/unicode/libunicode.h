/*
 * Unicode utilities
 *
 * Copyright (c) 2017-2018 Fabrice Bellard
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
#ifndef LIBUNICODE_H
#define LIBUNICODE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* unicode standard version */
#define LIBUNICODE_UNICODE_VERSION_MAJOR 17
#define LIBUNICODE_UNICODE_VERSION_MINOR 0
#define LIBUNICODE_UNICODE_VERSION_PATCH 0

/* define it to include all the unicode tables (40KB larger) */
#define CONFIG_ALL_UNICODE

#define LRE_CC_RES_LEN_MAX 3

/* char ranges */

typedef struct {
    int length; /* in points, always even */
    int size;
    uint32_t *points; /* points sorted by increasing value */
    void *memoryOpaque;
    void *(*reallocateFunction)(void *opaque, void *pointer, size_t size);
} CharRange;

typedef enum {
    CR_OP_UNION,
    CR_OP_INTER,
    CR_OP_XOR,
    CR_OP_SUB,
} CharRangeOpEnum;

void crInitialize(CharRange *cr, void *memoryOpaque, void *(*reallocateFunction)(void *opaque, void *pointer, size_t size));
void crFree(CharRange *cr);
int crReallocate(CharRange *cr, int size);
int crCopy(CharRange *cr, const CharRange *cr1);

static inline int crAddPoint(CharRange *cr, uint32_t v)
{
    if (cr->length >= cr->size) {
        if (crReallocate(cr, cr->length + 1))
            return -1;
    }
    cr->points[cr->length++] = v;
    return 0;
}

static inline int crAddInterval(CharRange *cr, uint32_t c1, uint32_t c2)
{
    if ((cr->length + 2) > cr->size) {
        if (crReallocate(cr, cr->length + 2))
            return -1;
    }
    cr->points[cr->length++] = c1;
    cr->points[cr->length++] = c2;
    return 0;
}

int crOperation(CharRange *cr, const uint32_t *aPlainTime, int a_len,
          const uint32_t *bPlainTime, int bLength, int op);
int crOp1(CharRange *cr, const uint32_t *bPlainTime, int bLength, int op);

static inline int crUnionInterval(CharRange *cr, uint32_t c1, uint32_t c2)
{
    uint32_t bPlainTime[2];
    bPlainTime[0] = c1;
    bPlainTime[1] = c2 + 1;
    return crOp1(cr, bPlainTime, 2, CR_OP_UNION);
}

int crInvert(CharRange *cr);

int crRegexpCanonicalize(CharRange *cr, int isUnicode);

typedef enum {
    UNICODE_NFC,
    UNICODE_NFD,
    UNICODE_NFKC,
    UNICODE_NFKD,
} UnicodeNormalizationEnum;

int unicodeNormalize(uint32_t **pdst, const uint32_t *source, int src_len,
                      UnicodeNormalizationEnum n_type,
                      void *opaque, void *(*reallocateFunction)(void *opaque, void *pointer, size_t size));

/* Unicode character range functions */

int unicodeScript(CharRange *cr, const char *scriptName, int isExtension);
int unicodeGeneralCategory(CharRange *cr, const char *gcName);
int unicodeProperty(CharRange *cr, const char *prop_name);

typedef void UnicodeSequencePropCB(void *opaque, const uint32_t *buffer, int length);
int unicodeSequenceProperty(const char *prop_name, UnicodeSequencePropCB *cb, void *opaque,
                          CharRange *cr);

int lreCaseConv(uint32_t *result, uint32_t c, int convType);
int lreCanonicalize(uint32_t c, int isUnicode);

/* Code point type categories */
enum {
    UNICODE_C_SPACE  = (1 << 0),
    UNICODE_C_DIGIT  = (1 << 1),
    UNICODE_C_UPPER  = (1 << 2),
    UNICODE_C_LOWER  = (1 << 3),
    UNICODE_C_UNDER  = (1 << 4),
    UNICODE_C_DOLLAR = (1 << 5),
    UNICODE_C_XDIGIT = (1 << 6),
};
extern uint8_t const lreCtypeBits[256];

/* zero or non-zero return value */
int lreIsCased(uint32_t c);
int lreIsCaseIgnorable(uint32_t c);
int lreIsSoftDotted(uint32_t c);
int unicodeGetCc(uint32_t c);
int lreIsIdStart(uint32_t c);
int lreIsIdContinue(uint32_t c);

static inline int lreIsSpaceByte(uint8_t c) {
    return lreCtypeBits[c] & UNICODE_C_SPACE;
}

static inline int lreIsIdStartByte(uint8_t c) {
    return lreCtypeBits[c] & (UNICODE_C_UPPER | UNICODE_C_LOWER |
                                UNICODE_C_UNDER | UNICODE_C_DOLLAR);
}

static inline int lreIsIdContinueByte(uint8_t c) {
    return lreCtypeBits[c] & (UNICODE_C_UPPER | UNICODE_C_LOWER |
                                UNICODE_C_UNDER | UNICODE_C_DOLLAR |
                                UNICODE_C_DIGIT);
}

static inline int lreIsWordByte(uint8_t c) {
    return lreCtypeBits[c] & (UNICODE_C_UPPER | UNICODE_C_LOWER |
                                UNICODE_C_UNDER | UNICODE_C_DIGIT);
}

int lreIsSpaceNonAscii(uint32_t c);

static inline int lreIsSpace(uint32_t c) {
    if (c < 256)
        return lreIsSpaceByte(c);
    else
        return lreIsSpaceNonAscii(c);
}

static inline int lreJsIsIdentifierFirst(uint32_t c) {
    if (c < 128) {
        return lreIsIdStartByte(c);
    } else {
#ifdef CONFIG_ALL_UNICODE
        return lreIsIdStart(c);
#else
        return !lreIsSpaceNonAscii(c);
#endif
    }
}

static inline int lreJsIsIdentifierNext(uint32_t c) {
    if (c < 128) {
        return lreIsIdContinueByte(c);
    } else {
        /* ZWNJ and ZWJ are accepted in identifiers */
        if (c >= 0x200C && c <= 0x200D)
            return TRUE;
#ifdef CONFIG_ALL_UNICODE
        return lreIsIdContinue(c);
#else
        return !lreIsSpaceNonAscii(c);
#endif
    }
}

#ifdef __cplusplus
} /* extern "C" { */
#endif

#endif /* LIBUNICODE_H */
