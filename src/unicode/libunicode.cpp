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
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "util/jsassert.h"

#include "util/cutils.h"
#include "unicode/libunicode.h"
#include "unicode/libunicode-table.h"

enum {
    RUN_TYPE_U,
    RUN_TYPE_L,
    RUN_TYPE_UF,
    RUN_TYPE_LF,
    RUN_TYPE_UL,
    RUN_TYPE_LSU,
    RUN_TYPE_U2L_399_EXT2,
    RUN_TYPE_UF_D20,
    RUN_TYPE_UF_D1_EXT,
    RUN_TYPE_U_EXT,
    RUN_TYPE_LF_EXT,
    RUN_TYPE_UF_EXT2,
    RUN_TYPE_LF_EXT2,
    RUN_TYPE_UF_EXT3,
};

static int lreCaseConv1(uint32_t c, int convType)
{
    uint32_t result[LRE_CC_RES_LEN_MAX];
    lreCaseConv(result, c, convType);
    return result[0];
}

/* case conversion using the table entry 'idx' with value 'v' */
static int lreCaseConvEntry(uint32_t *result, uint32_t c, int convType, uint32_t index, uint32_t v)
{
    uint32_t code, data, type, a, isLower;
    isLower = (convType != 0);
    type = (v >> (32 - 17 - 7 - 4)) & 0xf;
    data = ((v & 0xf) << 8) | case_conv_table2[index];
    code = v >> (32 - 17);
    switch(type) {
    case RUN_TYPE_U:
    case RUN_TYPE_L:
    case RUN_TYPE_UF:
    case RUN_TYPE_LF:
        if (convType == (type & 1) ||
            (type >= RUN_TYPE_UF && convType == 2)) {
            c = c - code + (case_conv_table1[data] >> (32 - 17));
        }
        break;
    case RUN_TYPE_UL:
        a = c - code;
        if ((a & 1) != (1 - isLower))
            break;
        c = (a ^ 1) + code;
        break;
    case RUN_TYPE_LSU:
        a = c - code;
        if (a == 1) {
            c += 2 * isLower - 1;
        } else if (a == (1 - isLower) * 2) {
            c += (2 * isLower - 1) * 2;
        }
        break;
    case RUN_TYPE_U2L_399_EXT2:
        if (!isLower) {
            result[0] = c - code + case_conv_ext[data >> 6];
            result[1] = 0x399;
            return 2;
        } else {
            c = c - code + case_conv_ext[data & 0x3f];
        }
        break;
    case RUN_TYPE_UF_D20:
        if (convType == 1)
            break;
        c = data + (convType == 2) * 0x20;
        break;
    case RUN_TYPE_UF_D1_EXT:
        if (convType == 1)
            break;
        c = case_conv_ext[data] + (convType == 2);
        break;
    case RUN_TYPE_U_EXT:
    case RUN_TYPE_LF_EXT:
        if (isLower != (type - RUN_TYPE_U_EXT))
            break;
        c = case_conv_ext[data];
        break;
    case RUN_TYPE_LF_EXT2:
        if (!isLower)
            break;
        result[0] = c - code + case_conv_ext[data >> 6];
        result[1] = case_conv_ext[data & 0x3f];
        return 2;
    case RUN_TYPE_UF_EXT2:
        if (convType == 1)
            break;
        result[0] = c - code + case_conv_ext[data >> 6];
        result[1] = case_conv_ext[data & 0x3f];
        if (convType == 2) {
            /* convert to lower */
            result[0] = lreCaseConv1(result[0], 1);
            result[1] = lreCaseConv1(result[1], 1);
        }
        return 2;
    default:
    case RUN_TYPE_UF_EXT3:
        if (convType == 1)
            break;
        result[0] = case_conv_ext[data >> 8];
        result[1] = case_conv_ext[(data >> 4) & 0xf];
        result[2] = case_conv_ext[data & 0xf];
        if (convType == 2) {
            /* convert to lower */
            result[0] = lreCaseConv1(result[0], 1);
            result[1] = lreCaseConv1(result[1], 1);
            result[2] = lreCaseConv1(result[2], 1);
        }
        return 3;
    }
    result[0] = c;
    return 1;
}

/* conv_type:
   0 = to upper
   1 = to lower
   2 = case folding (= to lower with modifications)
*/
int lreCaseConv(uint32_t *result, uint32_t c, int convType)
{
    if (c < 128) {
        if (convType) {
            if (c >= 'A' && c <= 'Z') {
                c = c - 'A' + 'a';
            }
        } else {
            if (c >= 'a' && c <= 'z') {
                c = c - 'a' + 'A';
            }
        }
    } else {
        uint32_t v, code, length;
        int index, indexMinimum, indexMaximum;

        indexMinimum = 0;
        indexMaximum = countof(case_conv_table1) - 1;
        while (indexMinimum <= indexMaximum) {
            index = (unsigned)(indexMaximum + indexMinimum) / 2;
            v = case_conv_table1[index];
            code = v >> (32 - 17);
            length = (v >> (32 - 17 - 7)) & 0x7f;
            if (c < code) {
                indexMaximum = index - 1;
            } else if (c >= code + length) {
                indexMinimum = index + 1;
            } else {
                return lreCaseConvEntry(result, c, convType, index, v);
            }
        }
    }
    result[0] = c;
    return 1;
}

static int lreCaseFoldingEntry(uint32_t c, uint32_t index, uint32_t v, BOOL isUnicode)
{
    uint32_t result[LRE_CC_RES_LEN_MAX];
    int length;

    if (isUnicode) {
        length = lreCaseConvEntry(result, c, 2, index, v);
        if (length == 1) {
            c = result[0];
        } else {
            /* handle the few specific multi-character cases (see
               unicode_gen.c:dump_case_folding_special_cases()) */
            if (c == 0xfb06) {
                c = 0xfb05;
            } else if (c == 0x01fd3) {
                c = 0x390;
            } else if (c == 0x01fe3) {
                c = 0x3b0;
            }
        }
    } else {
        if (likely(c < 128)) {
            if (c >= 'a' && c <= 'z')
                c = c - 'a' + 'A';
        } else {
            /* legacy regexp: to upper case if single char >= 128 */
            length = lreCaseConvEntry(result, c, FALSE, index, v);
            if (length == 1 && result[0] >= 128)
                c = result[0];
        }
    }
    return c;
}

/* JS regexp specific rules for case folding */
int lreCanonicalize(uint32_t c, BOOL isUnicode)
{
    if (c < 128) {
        /* fast case */
        if (isUnicode) {
            if (c >= 'A' && c <= 'Z') {
                c = c - 'A' + 'a';
            }
        } else {
            if (c >= 'a' && c <= 'z') {
                c = c - 'a' + 'A';
            }
        }
    } else {
        uint32_t v, code, length;
        int index, indexMinimum, indexMaximum;

        indexMinimum = 0;
        indexMaximum = countof(case_conv_table1) - 1;
        while (indexMinimum <= indexMaximum) {
            index = (unsigned)(indexMaximum + indexMinimum) / 2;
            v = case_conv_table1[index];
            code = v >> (32 - 17);
            length = (v >> (32 - 17 - 7)) & 0x7f;
            if (c < code) {
                indexMaximum = index - 1;
            } else if (c >= code + length) {
                indexMinimum = index + 1;
            } else {
                return lreCaseFoldingEntry(c, index, v, isUnicode);
            }
        }
    }
    return c;
}

static uint32_t getLe24(const uint8_t *pointer)
{
    return pointer[0] | (pointer[1] << 8) | (pointer[2] << 16);
}

#define UNICODE_INDEX_BLOCK_LEN 32

/* return -1 if not in table, otherwise the offset in the block */
static int getIndexPosition(uint32_t *pcode, uint32_t c,
                         const uint8_t *indexTable, int indexTableLength)
{
    uint32_t code, v;
    int indexMinimum, indexMaximum, index;

    indexMinimum = 0;
    v = getLe24(indexTable);
    code = v & ((1 << 21) - 1);
    if (c < code) {
        *pcode = 0;
        return 0;
    }
    indexMaximum = indexTableLength - 1;
    code = getLe24(indexTable + indexMaximum * 3);
    if (c >= code)
        return -1;
    /* invariant: tab[idx_min] <= c < tab2[idx_max] */
    while ((indexMaximum - indexMinimum) > 1) {
        index = (indexMaximum + indexMinimum) / 2;
        v = getLe24(indexTable + index * 3);
        code = v & ((1 << 21) - 1);
        if (c < code) {
            indexMaximum = index;
        } else {
            indexMinimum = index;
        }
    }
    v = getLe24(indexTable + indexMinimum * 3);
    *pcode = v & ((1 << 21) - 1);
    return (indexMinimum + 1) * UNICODE_INDEX_BLOCK_LEN + (v >> 21);
}

static BOOL lreIsInTable(uint32_t c, const uint8_t *table,
                            const uint8_t *indexTable, int indexTableLength)
{
    uint32_t code, b, bit;
    int position;
    const uint8_t *p;

    position = getIndexPosition(&code, c, indexTable, indexTableLength);
    if (position < 0)
        return FALSE; /* outside the table */
    p = table + position;
    bit = 0;
    /* Compressed run length encoding:
       00..3F: 2 packed lengths: 3-bit + 3-bit
       40..5F: 5-bits plus extra byte for length
       60..7F: 5-bits plus 2 extra bytes for length
       80..FF: 7-bit length
       lengths must be incremented to get character count
       Ranges alternate between false and true return value.
     */
    for(;;) {
        b = *p++;
        if (b < 64) {
            code += (b >> 3) + 1;
            if (c < code)
                return bit;
            bit ^= 1;
            code += (b & 7) + 1;
        } else if (b >= 0x80) {
            code += b - 0x80 + 1;
        } else if (b < 0x60) {
            code += (((b - 0x40) << 8) | p[0]) + 1;
            p++;
        } else {
            code += (((b - 0x60) << 16) | (p[0] << 8) | p[1]) + 1;
            p += 2;
        }
        if (c < code)
            return bit;
        bit ^= 1;
    }
}

BOOL lreIsCased(uint32_t c)
{
    uint32_t v, code, length;
    int index, indexMinimum, indexMaximum;

    indexMinimum = 0;
    indexMaximum = countof(case_conv_table1) - 1;
    while (indexMinimum <= indexMaximum) {
        index = (unsigned)(indexMaximum + indexMinimum) / 2;
        v = case_conv_table1[index];
        code = v >> (32 - 17);
        length = (v >> (32 - 17 - 7)) & 0x7f;
        if (c < code) {
            indexMaximum = index - 1;
        } else if (c >= code + length) {
            indexMinimum = index + 1;
        } else {
            return TRUE;
        }
    }
    return lreIsInTable(c, unicode_prop_Cased1_table,
                           unicode_prop_Cased1_index,
                           sizeof(unicode_prop_Cased1_index) / 3);
}

BOOL lreIsCaseIgnorable(uint32_t c)
{
    return lreIsInTable(c, unicode_prop_Case_Ignorable_table,
                           unicode_prop_Case_Ignorable_index,
                           sizeof(unicode_prop_Case_Ignorable_index) / 3);
}

BOOL lreIsSoftDotted(uint32_t c)
{
    return lreIsInTable(c, unicode_prop_Soft_Dotted_table,
                           unicode_prop_Soft_Dotted_index,
                           sizeof(unicode_prop_Soft_Dotted_index) / 3);
}

/* character range */

static __maybe_unused void crDump(CharRange *cr)
{
    int i;
    for(i = 0; i < cr->length; i++)
        printf("%d: 0x%04x\n", i, cr->points[i]);
}

static void *crDefaultReallocate(void *opaque, void *pointer, size_t size)
{
    return realloc(pointer, size);
}

void crInitialize(CharRange *cr, void *memoryOpaque, DynBufReallocFunc *reallocateFunction)
{
    cr->length = cr->size = 0;
    cr->points = NULL;
    cr->memoryOpaque = memoryOpaque;
    cr->reallocateFunction = reallocateFunction ? reallocateFunction : crDefaultReallocate;
}

void crFree(CharRange *cr)
{
    cr->reallocateFunction(cr->memoryOpaque, cr->points, 0);
}

int crReallocate(CharRange *cr, int size)
{
    int new_size;
    uint32_t *newBuffer;

    if (size > cr->size) {
        new_size = maximumInt(size, cr->size * 3 / 2);
        newBuffer = (uint32_t*)cr->reallocateFunction(cr->memoryOpaque, cr->points,
                                   new_size * sizeof(cr->points[0]));
        if (!newBuffer)
            return -1;
        cr->points = newBuffer;
        cr->size = new_size;
    }
    return 0;
}

int crCopy(CharRange *cr, const CharRange *cr1)
{
    if (crReallocate(cr, cr1->length))
        return -1;
    memcpy(cr->points, cr1->points, sizeof(cr->points[0]) * cr1->length);
    cr->length = cr1->length;
    return 0;
}

/* merge consecutive intervals and remove empty intervals */
static void crCompress(CharRange *cr)
{
    int i, j, k, length;
    uint32_t *pt;

    pt = cr->points;
    length = cr->length;
    i = 0;
    j = 0;
    k = 0;
    while ((i + 1) < length) {
        if (pt[i] == pt[i + 1]) {
            /* empty interval */
            i += 2;
        } else {
            j = i;
            while ((j + 3) < length && pt[j + 1] == pt[j + 2])
                j += 2;
            /* just copy */
            pt[k] = pt[i];
            pt[k + 1] = pt[j + 1];
            k += 2;
            i = j + 2;
        }
    }
    cr->length = k;
}

/* union or intersection */
int crOperation(CharRange *cr, const uint32_t *aPlainTime, int a_len,
          const uint32_t *bPlainTime, int bLength, int op)
{
    int aIndex, bIndex, isIn;
    uint32_t v;

    aIndex = 0;
    bIndex = 0;
    for(;;) {
        /* get one more point from a or b in increasing order */
        if (aIndex < a_len && bIndex < bLength) {
            if (aPlainTime[aIndex] < bPlainTime[bIndex]) {
                goto aAdd;
            } else if (aPlainTime[aIndex] == bPlainTime[bIndex]) {
                v = aPlainTime[aIndex];
                aIndex++;
                bIndex++;
            } else {
                goto bAdd;
            }
        } else if (aIndex < a_len) {
        aAdd:
            v = aPlainTime[aIndex++];
        } else if (bIndex < bLength) {
        bAdd:
            v = bPlainTime[bIndex++];
        } else {
            break;
        }
        /* add the point if the in/out status changes */
        switch(op) {
        case CR_OP_UNION:
            isIn = (aIndex & 1) | (bIndex & 1);
            break;
        case CR_OP_INTER:
            isIn = (aIndex & 1) & (bIndex & 1);
            break;
        case CR_OP_XOR:
            isIn = (aIndex & 1) ^ (bIndex & 1);
            break;
        case CR_OP_SUB:
            isIn = (aIndex & 1) & ((bIndex & 1) ^ 1);
            break;
        default:
            return -1; /* unknown operation */
        }
        if (isIn != (cr->length & 1)) {
            if (crAddPoint(cr, v))
                return -1;
        }
    }
    crCompress(cr);
    return 0;
}

int crOp1(CharRange *cr, const uint32_t *bPlainTime, int bLength, int op)
{
    CharRange a = *cr;
    int returnValue;
    cr->length = 0;
    cr->size = 0;
    cr->points = NULL;
    returnValue = crOperation(cr, a.points, a.length, bPlainTime, bLength, op);
    crFree(&a);
    return returnValue;
}

int crInvert(CharRange *cr)
{
    int length;
    length = cr->length;
    if (crReallocate(cr, length + 2))
        return -1;
    memmove(cr->points + 1, cr->points, length * sizeof(cr->points[0]));
    cr->points[0] = 0;
    cr->points[length + 1] = UINT32_MAX;
    cr->length = length + 2;
    crCompress(cr);
    return 0;
}

#define CASE_U (1 << 0)
#define CASE_L (1 << 1)
#define CASE_F (1 << 2)

/* use the case conversion table to generate range of characters.
   CASE_U: set char if modified by uppercasing,
   CASE_L: set char if modified by lowercasing,
   CASE_F: set char if modified by case folding,
 */
static int unicodeCase1(CharRange *cr, int caseMask)
{
#define MR(x) (1 << RUN_TYPE_ ## x)
    const uint32_t tableRunMask[3] = {
        MR(U) | MR(UF) | MR(UL) | MR(LSU) | MR(U2L_399_EXT2) | MR(UF_D20) |
        MR(UF_D1_EXT) | MR(U_EXT) | MR(UF_EXT2) | MR(UF_EXT3),

        MR(L) | MR(LF) | MR(UL) | MR(LSU) | MR(U2L_399_EXT2) | MR(LF_EXT) | MR(LF_EXT2),

        MR(UF) | MR(LF) | MR(UL) | MR(LSU) | MR(U2L_399_EXT2) | MR(LF_EXT) | MR(LF_EXT2) | MR(UF_D20) | MR(UF_D1_EXT) | MR(LF_EXT) | MR(UF_EXT2) | MR(UF_EXT3),
    };
#undef MR
    uint32_t mask, v, code, type, length, i, index;

    if (caseMask == 0)
        return 0;
    mask = 0;
    for(i = 0; i < 3; i++) {
        if ((caseMask >> i) & 1)
            mask |= tableRunMask[i];
    }
    for(index = 0; index < countof(case_conv_table1); index++) {
        v = case_conv_table1[index];
        type = (v >> (32 - 17 - 7 - 4)) & 0xf;
        code = v >> (32 - 17);
        length = (v >> (32 - 17 - 7)) & 0x7f;
        if ((mask >> type) & 1) {
            //            printf("%d: type=%d %04x %04x\n", idx, type, code, code + len - 1);
            switch(type) {
            case RUN_TYPE_UL:
                if ((caseMask & CASE_U) && (caseMask & (CASE_L | CASE_F)))
                    goto definitionCase;
                code += ((caseMask & CASE_U) != 0);
                for(i = 0; i < length; i += 2) {
                    if (crAddInterval(cr, code + i, code + i + 1))
                        return -1;
                }
                break;
            case RUN_TYPE_LSU:
                if ((caseMask & CASE_U) && (caseMask & (CASE_L | CASE_F)))
                    goto definitionCase;
                if (!(caseMask & CASE_U)) {
                    if (crAddInterval(cr, code, code + 1))
                        return -1;
                }
                if (crAddInterval(cr, code + 1, code + 2))
                    return -1;
                if (caseMask & CASE_U) {
                    if (crAddInterval(cr, code + 2, code + 3))
                        return -1;
                }
                break;
            default:
            definitionCase:
                if (crAddInterval(cr, code, code + length))
                    return -1;
                break;
            }
        }
    }
    return 0;
}

static int pointCompare(const void *p1, const void *p2, void *argument)
{
    uint32_t v1 = *(uint32_t *)p1;
    uint32_t v2 = *(uint32_t *)p2;
    return (v1 > v2) - (v1 < v2);
}

static void crSortAndRemoveOverlap(CharRange *cr)
{
    uint32_t start, end, start1, end1, i, j;

    /* the resulting ranges are not necessarily sorted and may overlap */
    rqsort(cr->points, cr->length / 2, sizeof(cr->points[0]) * 2, pointCompare, NULL);
    j = 0;
    for(i = 0; i < cr->length; ) {
        start = cr->points[i];
        end = cr->points[i + 1];
        i += 2;
        while (i < cr->length) {
            start1 = cr->points[i];
            end1 = cr->points[i + 1];
            if (start1 > end) {
                /* |------|
                 *           |-------| */
                break;
            } else if (end1 <= end) {
                /* |------|
                 *    |--| */
                i += 2;
            } else {
                /* |------|
                 *     |-------| */
                end = end1;
                i += 2;
            }
        }
        cr->points[j] = start;
        cr->points[j + 1] = end;
        j += 2;
    }
    cr->length = j;
}

/* canonicalize a character set using the JS regex case folding rules
   (see lre_canonicalize()) */
int crRegexpCanonicalize(CharRange *cr, BOOL isUnicode)
{
    CharRange crInter, crMask, crResult, crSubtract;
    uint32_t v, code, length, i, index, start, end, c, directStart, directEnd, d;

    crInitialize(&crMask, cr->memoryOpaque, cr->reallocateFunction);
    crInitialize(&crInter, cr->memoryOpaque, cr->reallocateFunction);
    crInitialize(&crResult, cr->memoryOpaque, cr->reallocateFunction);
    crInitialize(&crSubtract, cr->memoryOpaque, cr->reallocateFunction);

    if (unicodeCase1(&crMask, isUnicode ? CASE_F : CASE_U))
        goto fail;
    if (crOperation(&crInter, crMask.points, crMask.length, cr->points, cr->length, CR_OP_INTER))
        goto fail;

    if (crInvert(&crMask))
        goto fail;
    if (crOperation(&crSubtract, crMask.points, crMask.length, cr->points, cr->length, CR_OP_INTER))
        goto fail;

    /* cr_inter = cr & cr_mask */
    /* cr_sub = cr & ~cr_mask */

    /* use the case conversion table to compute the result */
    directStart = -1;
    directEnd = -1;
    index = 0;
    v = case_conv_table1[index];
    code = v >> (32 - 17);
    length = (v >> (32 - 17 - 7)) & 0x7f;
    for(i = 0; i < crInter.length; i += 2) {
        start = crInter.points[i];
        end = crInter.points[i + 1];

        for(c = start; c < end; c++) {
            for(;;) {
                if (c >= code && c < code + length)
                    break;
                index++;
                assert(index < countof(case_conv_table1));
                v = case_conv_table1[index];
                code = v >> (32 - 17);
                length = (v >> (32 - 17 - 7)) & 0x7f;
            }
            d = lreCaseFoldingEntry(c, index, v, isUnicode);
            /* try to merge with the current interval */
            if (directStart == -1) {
                directStart = d;
                directEnd = d + 1;
            } else if (directEnd == d) {
                directEnd++;
            } else {
                crAddInterval(&crResult, directStart, directEnd);
                directStart = d;
                directEnd = d + 1;
            }
        }
    }
    if (directStart != -1) {
        if (crAddInterval(&crResult, directStart, directEnd))
            goto fail;
    }

    /* the resulting ranges are not necessarily sorted and may overlap */
    crSortAndRemoveOverlap(&crResult);

    /* or with the character not affected by the case folding */
    cr->length = 0;
    if (crOperation(cr, crResult.points, crResult.length, crSubtract.points, crSubtract.length, CR_OP_UNION))
        goto fail;

    crFree(&crInter);
    crFree(&crMask);
    crFree(&crResult);
    crFree(&crSubtract);
    return 0;
 fail:
    crFree(&crInter);
    crFree(&crMask);
    crFree(&crResult);
    crFree(&crSubtract);
    return -1;
}

#ifdef CONFIG_ALL_UNICODE

BOOL lreIsIdStart(uint32_t c)
{
    return lreIsInTable(c, unicode_prop_ID_Start_table,
                           unicode_prop_ID_Start_index,
                           sizeof(unicode_prop_ID_Start_index) / 3);
}

BOOL lreIsIdContinue(uint32_t c)
{
    return lreIsIdStart(c) ||
        lreIsInTable(c, unicode_prop_ID_Continue1_table,
                        unicode_prop_ID_Continue1_index,
                        sizeof(unicode_prop_ID_Continue1_index) / 3);
}

#define UNICODE_DECOMP_LEN_MAX 18

typedef enum {
    DECOMP_TYPE_C1, /* 16 bit char */
    DECOMP_TYPE_L1, /* 16 bit char table */
    DECOMP_TYPE_L2,
    DECOMP_TYPE_L3,
    DECOMP_TYPE_L4,
    DECOMP_TYPE_L5, /* XXX: not used */
    DECOMP_TYPE_L6, /* XXX: could remove */
    DECOMP_TYPE_L7, /* XXX: could remove */
    DECOMP_TYPE_LL1, /* 18 bit char table */
    DECOMP_TYPE_LL2,
    DECOMP_TYPE_S1, /* 8 bit char table */
    DECOMP_TYPE_S2,
    DECOMP_TYPE_S3,
    DECOMP_TYPE_S4,
    DECOMP_TYPE_S5,
    DECOMP_TYPE_I1, /* increment 16 bit char value */
    DECOMP_TYPE_I2_0,
    DECOMP_TYPE_I2_1,
    DECOMP_TYPE_I3_1,
    DECOMP_TYPE_I3_2,
    DECOMP_TYPE_I4_1,
    DECOMP_TYPE_I4_2,
    DECOMP_TYPE_B1, /* 16 bit base + 8 bit offset */
    DECOMP_TYPE_B2,
    DECOMP_TYPE_B3,
    DECOMP_TYPE_B4,
    DECOMP_TYPE_B5,
    DECOMP_TYPE_B6,
    DECOMP_TYPE_B7,
    DECOMP_TYPE_B8,
    DECOMP_TYPE_B18,
    DECOMP_TYPE_LS2,
    DECOMP_TYPE_PAT3,
    DECOMP_TYPE_S2_UL,
    DECOMP_TYPE_LS2_UL,
} DecompTypeEnum;

static uint32_t unicodeGetShortCode(uint32_t c)
{
    static const uint16_t unicodeShortTable[2] = { 0x2044, 0x2215 };

    if (c < 0x80)
        return c;
    else if (c < 0x80 + 0x50)
        return c - 0x80 + 0x300;
    else
        return unicodeShortTable[c - 0x80 - 0x50];
}

static uint32_t unicodeGetLowerSimple(uint32_t c)
{
    if (c < 0x100 || (c >= 0x410 && c <= 0x42f))
        c += 0x20;
    else
        c++;
    return c;
}

static uint16_t unicodeGet16(const uint8_t *p)
{
    return p[0] | (p[1] << 8);
}

static int unicodeDecompEntry(uint32_t *result, uint32_t c,
                                int index, uint32_t code, uint32_t length,
                                uint32_t type)
{
    uint32_t c1;
    int l, i, p;
    const uint8_t *d;

    if (type == DECOMP_TYPE_C1) {
        result[0] = unicode_decomp_table2[index];
        return 1;
    } else {
        d = unicode_decomp_data + unicode_decomp_table2[index];
        switch(type) {
        case DECOMP_TYPE_L1:
        case DECOMP_TYPE_L2:
        case DECOMP_TYPE_L3:
        case DECOMP_TYPE_L4:
        case DECOMP_TYPE_L5:
        case DECOMP_TYPE_L6:
        case DECOMP_TYPE_L7:
            l = type - DECOMP_TYPE_L1 + 1;
            d += (c - code) * l * 2;
            for(i = 0; i < l; i++) {
                if ((result[i] = unicodeGet16(d + 2 * i)) == 0)
                    return 0;
            }
            return l;
        case DECOMP_TYPE_LL1:
        case DECOMP_TYPE_LL2:
            {
                uint32_t k, p;
                l = type - DECOMP_TYPE_LL1 + 1;
                k = (c - code) * l;
                p = length * l * 2;
                for(i = 0; i < l; i++) {
                    c1 = unicodeGet16(d + 2 * k) |
                        (((d[p + (k / 4)] >> ((k % 4) * 2)) & 3) << 16);
                    if (!c1)
                        return 0;
                    result[i] = c1;
                    k++;
                }
            }
            return l;
        case DECOMP_TYPE_S1:
        case DECOMP_TYPE_S2:
        case DECOMP_TYPE_S3:
        case DECOMP_TYPE_S4:
        case DECOMP_TYPE_S5:
            l = type - DECOMP_TYPE_S1 + 1;
            d += (c - code) * l;
            for(i = 0; i < l; i++) {
                if ((result[i] = unicodeGetShortCode(d[i])) == 0)
                    return 0;
            }
            return l;
        case DECOMP_TYPE_I1:
            l = 1;
            p = 0;
            goto decompTypeI;
        case DECOMP_TYPE_I2_0:
        case DECOMP_TYPE_I2_1:
        case DECOMP_TYPE_I3_1:
        case DECOMP_TYPE_I3_2:
        case DECOMP_TYPE_I4_1:
        case DECOMP_TYPE_I4_2:
            l = 2 + ((type - DECOMP_TYPE_I2_0) >> 1);
            p = ((type - DECOMP_TYPE_I2_0) & 1) + (l > 2);
        decompTypeI:
            for(i = 0; i < l; i++) {
                c1 = unicodeGet16(d + 2 * i);
                if (i == p)
                    c1 += c - code;
                result[i] = c1;
            }
            return l;
        case DECOMP_TYPE_B18:
            l = 18;
            goto decompTypeB;
        case DECOMP_TYPE_B1:
        case DECOMP_TYPE_B2:
        case DECOMP_TYPE_B3:
        case DECOMP_TYPE_B4:
        case DECOMP_TYPE_B5:
        case DECOMP_TYPE_B6:
        case DECOMP_TYPE_B7:
        case DECOMP_TYPE_B8:
            l = type - DECOMP_TYPE_B1 + 1;
        decompTypeB:
            {
                uint32_t cMinimum;
                cMinimum = unicodeGet16(d);
                d += 2 + (c - code) * l;
                for(i = 0; i < l; i++) {
                    c1 = d[i];
                    if (c1 == 0xff)
                        c1 = 0x20;
                    else
                        c1 += cMinimum;
                    result[i] = c1;
                }
            }
            return l;
        case DECOMP_TYPE_LS2:
            d += (c - code) * 3;
            if (!(result[0] = unicodeGet16(d)))
                return 0;
            result[1] = unicodeGetShortCode(d[2]);
            return 2;
        case DECOMP_TYPE_PAT3:
            result[0] = unicodeGet16(d);
            result[2] = unicodeGet16(d + 2);
            d += 4 + (c - code) * 2;
            result[1] = unicodeGet16(d);
            return 3;
        case DECOMP_TYPE_S2_UL:
        case DECOMP_TYPE_LS2_UL:
            c1 = c - code;
            if (type == DECOMP_TYPE_S2_UL) {
                d += c1 & ~1;
                c = unicodeGetShortCode(*d);
                d++;
            } else {
                d += (c1 >> 1) * 3;
                c = unicodeGet16(d);
                d += 2;
            }
            if (c1 & 1)
                c = unicodeGetLowerSimple(c);
            result[0] = c;
            result[1] = unicodeGetShortCode(*d);
            return 2;
        }
    }
    return 0;
}


/* return the length of the decomposition (length <=
   UNICODE_DECOMP_LEN_MAX) or 0 if no decomposition */
static int unicodeDecompChar(uint32_t *result, uint32_t c, BOOL isCompat1)
{
    uint32_t v, type, isCompat, code, length;
    int indexMinimum, indexMaximum, index;

    indexMinimum = 0;
    indexMaximum = countof(unicode_decomp_table1) - 1;
    while (indexMinimum <= indexMaximum) {
        index = (indexMaximum + indexMinimum) / 2;
        v = unicode_decomp_table1[index];
        code = v >> (32 - 18);
        length = (v >> (32 - 18 - 7)) & 0x7f;
        //        printf("idx=%d code=%05x len=%d\n", idx, code, len);
        if (c < code) {
            indexMaximum = index - 1;
        } else if (c >= code + length) {
            indexMinimum = index + 1;
        } else {
            isCompat = v & 1;
            if (isCompat1 < isCompat)
                break;
            type = (v >> (32 - 18 - 7 - 6)) & 0x3f;
            return unicodeDecompEntry(result, c, index, code, length, type);
        }
    }
    return 0;
}

/* return 0 if no pair found */
static int unicodeComposePair(uint32_t c0, uint32_t c1)
{
    uint32_t code, length, type, v, idx1, directIndex, directOffset, ch;
    int indexMinimum, indexMaximum, index, d;
    uint32_t pair[2];

    indexMinimum = 0;
    indexMaximum = countof(unicode_comp_table) - 1;
    while (indexMinimum <= indexMaximum) {
        index = (indexMaximum + indexMinimum) / 2;
        idx1 = unicode_comp_table[index];

        /* idx1 represent an entry of the decomposition table */
        directIndex = idx1 >> 6;
        directOffset = idx1 & 0x3f;
        v = unicode_decomp_table1[directIndex];
        code = v >> (32 - 18);
        length = (v >> (32 - 18 - 7)) & 0x7f;
        type = (v >> (32 - 18 - 7 - 6)) & 0x3f;
        ch = code + directOffset;
        unicodeDecompEntry(pair, ch, directIndex, code, length, type);
        d = c0 - pair[0];
        if (d == 0)
            d = c1 - pair[1];
        if (d < 0) {
            indexMaximum = index - 1;
        } else if (d > 0) {
            indexMinimum = index + 1;
        } else {
            return ch;
        }
    }
    return 0;
}

/* return the combining class of character c (between 0 and 255) */
int unicodeGetCc(uint32_t c)
{
    uint32_t code, n, type, cc, c1, b;
    int position;
    const uint8_t *p;

    position = getIndexPosition(&code, c,
                        unicode_cc_index, sizeof(unicode_cc_index) / 3);
    if (position < 0)
        return 0;
    p = unicode_cc_table + position;
    /* Compressed run length encoding:
       - 2 high order bits are combining class type
       -         0:0, 1:230, 2:extra byte linear progression, 3:extra byte
       - 00..2F: range length (add 1)
       - 30..37: 3-bit range-length + 1 extra byte
       - 38..3F: 3-bit range-length + 2 extra byte
     */
    for(;;) {
        b = *p++;
        type = b >> 6;
        n = b & 0x3f;
        if (n < 48) {
        } else if (n < 56) {
            n = (n - 48) << 8;
            n |= *p++;
            n += 48;
        } else {
            n = (n - 56) << 8;
            n |= *p++ << 8;
            n |= *p++;
            n += 48 + (1 << 11);
        }
        if (type <= 1)
            p++;
        c1 = code + n + 1;
        if (c < c1) {
            switch(type) {
            case 0:
                cc = p[-1];
                break;
            case 1:
                cc = p[-1] + c - code;
                break;
            case 2:
                cc = 0;
                break;
            default:
            case 3:
                cc = 230;
                break;
            }
            return cc;
        }
        code = c1;
    }
}

static void sortCc(int *buffer, int length)
{
    int i, j, k, cc, cc1, start, ch1;

    for(i = 0; i < length; i++) {
        cc = unicodeGetCc(buffer[i]);
        if (cc != 0) {
            start = i;
            j = i + 1;
            while (j < length) {
                ch1 = buffer[j];
                cc1 = unicodeGetCc(ch1);
                if (cc1 == 0)
                    break;
                k = j - 1;
                while (k >= start) {
                    if (unicodeGetCc(buffer[k]) <= cc1)
                        break;
                    buffer[k + 1] = buffer[k];
                    k--;
                }
                buffer[k + 1] = ch1;
                j++;
            }
#if 0
            printf("cc:");
            for(k = start; k < j; k++) {
                printf(" %3d", unicodeGetCc(buffer[k]));
            }
            printf("\n");
#endif
            i = j;
        }
    }
}

static void toNfdRec(DynBuf *dynamicBuffer,
                       const int *source, int src_len, int isCompat)
{
    uint32_t c, v;
    int i, l;
    uint32_t result[UNICODE_DECOMP_LEN_MAX];

    for(i = 0; i < src_len; i++) {
        c = source[i];
        if (c >= 0xac00 && c < 0xd7a4) {
            /* Hangul decomposition */
            c -= 0xac00;
            dynamicBufferPutU32(dynamicBuffer, 0x1100 + c / 588);
            dynamicBufferPutU32(dynamicBuffer, 0x1161 + (c % 588) / 28);
            v = c % 28;
            if (v != 0)
                dynamicBufferPutU32(dynamicBuffer, 0x11a7 + v);
        } else {
            l = unicodeDecompChar(result, c, isCompat);
            if (l) {
                toNfdRec(dynamicBuffer, (int *)result, l, isCompat);
            } else {
                dynamicBufferPutU32(dynamicBuffer, c);
            }
        }
    }
}

/* return 0 if not found */
static int composePair(uint32_t c0, uint32_t c1)
{
    /* Hangul composition */
    if (c0 >= 0x1100 && c0 < 0x1100 + 19 &&
        c1 >= 0x1161 && c1 < 0x1161 + 21) {
        return 0xac00 + (c0 - 0x1100) * 588 + (c1 - 0x1161) * 28;
    } else if (c0 >= 0xac00 && c0 < 0xac00 + 11172 &&
               (c0 - 0xac00) % 28 == 0 &&
               c1 >= 0x11a7 && c1 < 0x11a7 + 28) {
        return c0 + c1 - 0x11a7;
    } else {
        return unicodeComposePair(c0, c1);
    }
}

int unicodeNormalize(uint32_t **pdst, const uint32_t *source, int src_len,
                      UnicodeNormalizationEnum n_type,
                      void *opaque, DynBufReallocFunc *reallocateFunction)
{
    int *buffer, bufferLength, i, p, starterPosition, cc, lastCc, outLength;
    BOOL isCompat;
    DynBuf dynamicBufferS, *dynamicBuffer = &dynamicBufferS;

    isCompat = n_type >> 1;

    dynamicBufferInit2(dynamicBuffer, opaque, reallocateFunction);
    if (dynamicBufferClaim(dynamicBuffer, sizeof(int) * src_len))
        goto fail;

    /* common case: latin1 is unaffected by NFC */
    if (n_type == UNICODE_NFC) {
        for(i = 0; i < src_len; i++) {
            if (source[i] >= 0x100)
                goto notLatin1;
        }
        buffer = (int *)dynamicBuffer->buffer;
        if (src_len != 0)
            memcpy(buffer, source, src_len * sizeof(int));
        *pdst = (uint32_t *)buffer;
        return src_len;
    notLatin1: ;
    }

    toNfdRec(dynamicBuffer, (const int *)source, src_len, isCompat);
    if (dynamicBufferError(dynamicBuffer)) {
    fail:
        *pdst = NULL;
        return -1;
    }
    buffer = (int *)dynamicBuffer->buffer;
    bufferLength = dynamicBuffer->size / sizeof(int);

    sortCc(buffer, bufferLength);

    if (bufferLength <= 1 || (n_type & 1) != 0) {
        /* NFD / NFKD */
        *pdst = (uint32_t *)buffer;
        return bufferLength;
    }

    i = 1;
    outLength = 1;
    while (i < bufferLength) {
        /* find the starter character and test if it is blocked from
           the character at 'i' */
        lastCc = unicodeGetCc(buffer[i]);
        starterPosition = outLength - 1;
        while (starterPosition >= 0) {
            cc = unicodeGetCc(buffer[starterPosition]);
            if (cc == 0)
                break;
            if (cc >= lastCc)
                goto next;
            lastCc = 256;
            starterPosition--;
        }
        if (starterPosition >= 0 &&
            (p = composePair(buffer[starterPosition], buffer[i])) != 0) {
            buffer[starterPosition] = p;
            i++;
        } else {
        next:
            buffer[outLength++] = buffer[i++];
        }
    }
    *pdst = (uint32_t *)buffer;
    return outLength;
}

/* char ranges for various unicode properties */

static int unicodeFindName(const char *nameTable, const char *name)
{
    const char *p, *r;
    int position;
    size_t name_len, length;

    p = nameTable;
    position = 0;
    name_len = strlen(name);
    while (*p) {
        for(;;) {
            r = strchr(p, ',');
            if (!r)
                length = strlen(p);
            else
                length = r - p;
            if (length == name_len && !memcmp(p, name, name_len))
                return position;
            p += length + 1;
            if (!r)
                break;
        }
        position++;
    }
    return -1;
}

/* 'cr' must be initialized and empty. Return 0 if OK, -1 if error, -2
   if not found */
int unicodeScript(CharRange *cr,
                   const char *scriptName, BOOL isExtension)
{
    int scriptIndex;
    const uint8_t *p, *p_end;
    uint32_t c, c1, b, n, v, vLength, i, type;
    CharRange cr1S, *cr1;
    CharRange cr2S, *cr2 = &cr2S;
    BOOL isCommon;

    scriptIndex = unicodeFindName(unicode_script_name_table, scriptName);
    if (scriptIndex < 0)
        return -2;

    isCommon = (scriptIndex == UNICODE_SCRIPT_Common ||
                 scriptIndex == UNICODE_SCRIPT_Inherited);
    if (isExtension) {
        cr1 = &cr1S;
        crInitialize(cr1, cr->memoryOpaque, cr->reallocateFunction);
        crInitialize(cr2, cr->memoryOpaque, cr->reallocateFunction);
    } else {
        cr1 = cr;
    }

    p = unicode_script_table;
    p_end = unicode_script_table + countof(unicode_script_table);
    c = 0;
    while (p < p_end) {
        b = *p++;
        type = b >> 7;
        n = b & 0x7f;
        if (n < 96) {
        } else if (n < 112) {
            n = (n - 96) << 8;
            n |= *p++;
            n += 96;
        } else {
            n = (n - 112) << 16;
            n |= *p++ << 8;
            n |= *p++;
            n += 96 + (1 << 12);
        }
        c1 = c + n + 1;
        if (type != 0) {
            v = *p++;
            if (v == scriptIndex || scriptIndex == UNICODE_SCRIPT_Unknown) {
                if (crAddInterval(cr1, c, c1))
                    goto fail;
            }
        }
        c = c1;
    }
    if (scriptIndex == UNICODE_SCRIPT_Unknown) {
        /* Unknown is all the characters outside scripts */
        if (crInvert(cr1))
            goto fail;
    }

    if (isExtension) {
        /* add the script extensions */
        p = unicode_script_ext_table;
        p_end = unicode_script_ext_table + countof(unicode_script_ext_table);
        c = 0;
        while (p < p_end) {
            b = *p++;
            if (b < 128) {
                n = b;
            } else if (b < 128 + 64) {
                n = (b - 128) << 8;
                n |= *p++;
                n += 128;
            } else {
                n = (b - 128 - 64) << 16;
                n |= *p++ << 8;
                n |= *p++;
                n += 128 + (1 << 14);
            }
            c1 = c + n + 1;
            vLength = *p++;
            if (isCommon) {
                if (vLength != 0) {
                    if (crAddInterval(cr2, c, c1))
                        goto fail;
                }
            } else {
                for(i = 0; i < vLength; i++) {
                    if (p[i] == scriptIndex) {
                        if (crAddInterval(cr2, c, c1))
                            goto fail;
                        break;
                    }
                }
            }
            p += vLength;
            c = c1;
        }
        if (isCommon) {
            /* remove all the characters with script extensions */
            if (crInvert(cr2))
                goto fail;
            if (crOperation(cr, cr1->points, cr1->length, cr2->points, cr2->length,
                      CR_OP_INTER))
                goto fail;
        } else {
            if (crOperation(cr, cr1->points, cr1->length, cr2->points, cr2->length,
                      CR_OP_UNION))
                goto fail;
        }
        crFree(cr1);
        crFree(cr2);
    }
    return 0;
 fail:
    if (isExtension) {
        crFree(cr1);
        crFree(cr2);
    }
    return -1;
}

#define M(id) (1U << UNICODE_GC_ ## id)

static int unicodeGeneralCategory1(CharRange *cr, uint32_t gcMask)
{
    const uint8_t *p, *p_end;
    uint32_t c, c0, b, n, v;

    p = unicode_gc_table;
    p_end = unicode_gc_table + countof(unicode_gc_table);
    c = 0;
    /* Compressed range encoding:
       initial byte:
       bits 0..4: category number (special case 31)
       bits 5..7: range length (add 1)
       special case bits 5..7 == 7: read an extra byte
       - 00..7F: range length (add 7 + 1)
       - 80..BF: 6-bits plus extra byte for range length (add 7 + 128)
       - C0..FF: 6-bits plus 2 extra bytes for range length (add 7 + 128 + 16384)
     */
    while (p < p_end) {
        b = *p++;
        n = b >> 5;
        v = b & 0x1f;
        if (n == 7) {
            n = *p++;
            if (n < 128) {
                n += 7;
            } else if (n < 128 + 64) {
                n = (n - 128) << 8;
                n |= *p++;
                n += 7 + 128;
            } else {
                n = (n - 128 - 64) << 16;
                n |= *p++ << 8;
                n |= *p++;
                n += 7 + 128 + (1 << 14);
            }
        }
        c0 = c;
        c += n + 1;
        if (v == 31) {
            /* run of Lu / Ll */
            b = gcMask & (M(Lu) | M(Ll));
            if (b != 0) {
                if (b == (M(Lu) | M(Ll))) {
                    goto add_range;
                } else {
                    c0 += ((gcMask & M(Ll)) != 0);
                    for(; c0 < c; c0 += 2) {
                        if (crAddInterval(cr, c0, c0 + 1))
                            return -1;
                    }
                }
            }
        } else if ((gcMask >> v) & 1) {
        add_range:
            if (crAddInterval(cr, c0, c))
                return -1;
        }
    }
    return 0;
}

static int unicodeProp1(CharRange *cr, int propertyIndex)
{
    const uint8_t *p, *p_end;
    uint32_t c, c0, b, bit;

    p = unicode_prop_table[propertyIndex];
    p_end = p + unicode_prop_len_table[propertyIndex];
    c = 0;
    bit = 0;
    /* Compressed range encoding:
       00..3F: 2 packed lengths: 3-bit + 3-bit
       40..5F: 5-bits plus extra byte for length
       60..7F: 5-bits plus 2 extra bytes for length
       80..FF: 7-bit length
       lengths must be incremented to get character count
       Ranges alternate between false and true return value.
     */
    while (p < p_end) {
        c0 = c;
        b = *p++;
        if (b < 64) {
            c += (b >> 3) + 1;
            if (bit)  {
                if (crAddInterval(cr, c0, c))
                    return -1;
            }
            bit ^= 1;
            c0 = c;
            c += (b & 7) + 1;
        } else if (b >= 0x80) {
            c += b - 0x80 + 1;
        } else if (b < 0x60) {
            c += (((b - 0x40) << 8) | p[0]) + 1;
            p++;
        } else {
            c += (((b - 0x60) << 16) | (p[0] << 8) | p[1]) + 1;
            p += 2;
        }
        if (bit)  {
            if (crAddInterval(cr, c0, c))
                return -1;
        }
        bit ^= 1;
    }
    return 0;
}

typedef enum {
    POP_GC,
    POP_PROP,
    POP_CASE,
    POP_UNION,
    POP_INTER,
    POP_XOR,
    POP_INVERT,
    POP_END,
} PropOPEnum;

#define POP_STACK_LEN_MAX 4

static int unicodePropertyOperations(CharRange *cr, ...)
{
    va_list ap;
    CharRange stack[POP_STACK_LEN_MAX];
    int stackLength, op, returnValue, i;
    uint32_t a;

    va_start(ap, cr);
    stackLength = 0;
    for(;;) {
        op = va_arg(ap, int);
        switch(op) {
        case POP_GC:
            assert(stackLength < POP_STACK_LEN_MAX);
            a = va_arg(ap, int);
            crInitialize(&stack[stackLength++], cr->memoryOpaque, cr->reallocateFunction);
            if (unicodeGeneralCategory1(&stack[stackLength - 1], a))
                goto fail;
            break;
        case POP_PROP:
            assert(stackLength < POP_STACK_LEN_MAX);
            a = va_arg(ap, int);
            crInitialize(&stack[stackLength++], cr->memoryOpaque, cr->reallocateFunction);
            if (unicodeProp1(&stack[stackLength - 1], a))
                goto fail;
            break;
        case POP_CASE:
            assert(stackLength < POP_STACK_LEN_MAX);
            a = va_arg(ap, int);
            crInitialize(&stack[stackLength++], cr->memoryOpaque, cr->reallocateFunction);
            if (unicodeCase1(&stack[stackLength - 1], a))
                goto fail;
            break;
        case POP_UNION:
        case POP_INTER:
        case POP_XOR:
            {
                CharRange *cr1, *cr2, *cr3;
                assert(stackLength >= 2);
                assert(stackLength < POP_STACK_LEN_MAX);
                cr1 = &stack[stackLength - 2];
                cr2 = &stack[stackLength - 1];
                cr3 = &stack[stackLength++];
                crInitialize(cr3, cr->memoryOpaque, cr->reallocateFunction);
                /* CR_OP_XOR may be used here */
                if (crOperation(cr3, cr1->points, cr1->length,
                          cr2->points, cr2->length, op - POP_UNION + CR_OP_UNION))
                    goto fail;
                crFree(cr1);
                crFree(cr2);
                *cr1 = *cr3;
                stackLength -= 2;
            }
            break;
        case POP_INVERT:
            assert(stackLength >= 1);
            if (crInvert(&stack[stackLength - 1]))
                goto fail;
            break;
        case POP_END:
            goto done;
        default:
            goto fail; /* unknown program opcode */
        }
    }
 done:
    assert(stackLength == 1);
    returnValue = crCopy(cr, &stack[0]);
    crFree(&stack[0]);
    return returnValue;
 fail:
    for(i = 0; i < stackLength; i++)
        crFree(&stack[i]);
    return -1;
}

static const uint32_t unicodeGcMaskTable[] = {
    M(Lu) | M(Ll) | M(Lt), /* LC */
    M(Lu) | M(Ll) | M(Lt) | M(Lm) | M(Lo), /* L */
    M(Mn) | M(Mc) | M(Me), /* M */
    M(Nd) | M(Nl) | M(No), /* N */
    M(Sm) | M(Sc) | M(Sk) | M(So), /* S */
    M(Pc) | M(Pd) | M(Ps) | M(Pe) | M(Pi) | M(Pf) | M(Po), /* P */
    M(Zs) | M(Zl) | M(Zp), /* Z */
    M(Cc) | M(Cf) | M(Cs) | M(Co) | M(Cn), /* C */
};

/* 'cr' must be initialized and empty. Return 0 if OK, -1 if error, -2
   if not found */
int unicodeGeneralCategory(CharRange *cr, const char *gcName)
{
    int gcIndex;
    uint32_t gcMask;

    gcIndex = unicodeFindName(unicode_gc_name_table, gcName);
    if (gcIndex < 0)
        return -2;
    if (gcIndex <= UNICODE_GC_Co) {
        gcMask = (uint64_t)1 << gcIndex;
    } else {
        gcMask = unicodeGcMaskTable[gcIndex - UNICODE_GC_LC];
    }
    return unicodeGeneralCategory1(cr, gcMask);
}


/* 'cr' must be initialized and empty. Return 0 if OK, -1 if error, -2
   if not found */
int unicodeProperty(CharRange *cr, const char *prop_name)
{
    int propertyIndex, returnValue;

    propertyIndex = unicodeFindName(unicode_prop_name_table, prop_name);
    if (propertyIndex < 0)
        return -2;
    propertyIndex += UNICODE_PROP_ASCII_Hex_Digit;

    returnValue = 0;
    switch(propertyIndex) {
    case UNICODE_PROP_ASCII:
        if (crAddInterval(cr, 0x00, 0x7f + 1))
            return -1;
        break;
    case UNICODE_PROP_Any:
        if (crAddInterval(cr, 0x00000, 0x10ffff + 1))
            return -1;
        break;
    case UNICODE_PROP_Assigned:
        returnValue = unicodePropertyOperations(cr,
                               POP_GC, M(Cn),
                               POP_INVERT,
                               POP_END);
        break;
    case UNICODE_PROP_Math:
        returnValue = unicodePropertyOperations(cr,
                               POP_GC, M(Sm),
                               POP_PROP, UNICODE_PROP_Other_Math,
                               POP_UNION,
                               POP_END);
        break;
    case UNICODE_PROP_Lowercase:
        returnValue = unicodePropertyOperations(cr,
                               POP_GC, M(Ll),
                               POP_PROP, UNICODE_PROP_Other_Lowercase,
                               POP_UNION,
                               POP_END);
        break;
    case UNICODE_PROP_Uppercase:
        returnValue = unicodePropertyOperations(cr,
                               POP_GC, M(Lu),
                               POP_PROP, UNICODE_PROP_Other_Uppercase,
                               POP_UNION,
                               POP_END);
        break;
    case UNICODE_PROP_Cased:
        returnValue = unicodePropertyOperations(cr,
                               POP_GC, M(Lu) | M(Ll) | M(Lt),
                               POP_PROP, UNICODE_PROP_Other_Uppercase,
                               POP_UNION,
                               POP_PROP, UNICODE_PROP_Other_Lowercase,
                               POP_UNION,
                               POP_END);
        break;
    case UNICODE_PROP_Alphabetic:
        returnValue = unicodePropertyOperations(cr,
                               POP_GC, M(Lu) | M(Ll) | M(Lt) | M(Lm) | M(Lo) | M(Nl),
                               POP_PROP, UNICODE_PROP_Other_Uppercase,
                               POP_UNION,
                               POP_PROP, UNICODE_PROP_Other_Lowercase,
                               POP_UNION,
                               POP_PROP, UNICODE_PROP_Other_Alphabetic,
                               POP_UNION,
                               POP_END);
        break;
    case UNICODE_PROP_Grapheme_Base:
        returnValue = unicodePropertyOperations(cr,
                               POP_GC, M(Cc) | M(Cf) | M(Cs) | M(Co) | M(Cn) | M(Zl) | M(Zp) | M(Me) | M(Mn),
                               POP_PROP, UNICODE_PROP_Other_Grapheme_Extend,
                               POP_UNION,
                               POP_INVERT,
                               POP_END);
        break;
    case UNICODE_PROP_Grapheme_Extend:
        returnValue = unicodePropertyOperations(cr,
                               POP_GC, M(Me) | M(Mn),
                               POP_PROP, UNICODE_PROP_Other_Grapheme_Extend,
                               POP_UNION,
                               POP_END);
        break;
    case UNICODE_PROP_XID_Start:
        returnValue = unicodePropertyOperations(cr,
                               POP_GC, M(Lu) | M(Ll) | M(Lt) | M(Lm) | M(Lo) | M(Nl),
                               POP_PROP, UNICODE_PROP_Other_ID_Start,
                               POP_UNION,
                               POP_PROP, UNICODE_PROP_Pattern_Syntax,
                               POP_PROP, UNICODE_PROP_Pattern_White_Space,
                               POP_UNION,
                               POP_PROP, UNICODE_PROP_XID_Start1,
                               POP_UNION,
                               POP_INVERT,
                               POP_INTER,
                               POP_END);
        break;
    case UNICODE_PROP_XID_Continue:
        returnValue = unicodePropertyOperations(cr,
                               POP_GC, M(Lu) | M(Ll) | M(Lt) | M(Lm) | M(Lo) | M(Nl) |
                               M(Mn) | M(Mc) | M(Nd) | M(Pc),
                               POP_PROP, UNICODE_PROP_Other_ID_Start,
                               POP_UNION,
                               POP_PROP, UNICODE_PROP_Other_ID_Continue,
                               POP_UNION,
                               POP_PROP, UNICODE_PROP_Pattern_Syntax,
                               POP_PROP, UNICODE_PROP_Pattern_White_Space,
                               POP_UNION,
                               POP_PROP, UNICODE_PROP_XID_Continue1,
                               POP_UNION,
                               POP_INVERT,
                               POP_INTER,
                               POP_END);
        break;
    case UNICODE_PROP_Changes_When_Uppercased:
        returnValue = unicodeCase1(cr, CASE_U);
        break;
    case UNICODE_PROP_Changes_When_Lowercased:
        returnValue = unicodeCase1(cr, CASE_L);
        break;
    case UNICODE_PROP_Changes_When_Casemapped:
        returnValue = unicodeCase1(cr, CASE_U | CASE_L | CASE_F);
        break;
    case UNICODE_PROP_Changes_When_Titlecased:
        returnValue = unicodePropertyOperations(cr,
                               POP_CASE, CASE_U,
                               POP_PROP, UNICODE_PROP_Changes_When_Titlecased1,
                               POP_XOR,
                               POP_END);
        break;
    case UNICODE_PROP_Changes_When_Casefolded:
        returnValue = unicodePropertyOperations(cr,
                               POP_CASE, CASE_F,
                               POP_PROP, UNICODE_PROP_Changes_When_Casefolded1,
                               POP_XOR,
                               POP_END);
        break;
    case UNICODE_PROP_Changes_When_NFKC_Casefolded:
        returnValue = unicodePropertyOperations(cr,
                               POP_CASE, CASE_F,
                               POP_PROP, UNICODE_PROP_Changes_When_NFKC_Casefolded1,
                               POP_XOR,
                               POP_END);
        break;
#if 0
    case UNICODE_PROP_ID_Start:
        returnValue = unicodePropertyOperations(cr,
                               POP_GC, M(Lu) | M(Ll) | M(Lt) | M(Lm) | M(Lo) | M(Nl),
                               POP_PROP, UNICODE_PROP_Other_ID_Start,
                               POP_UNION,
                               POP_PROP, UNICODE_PROP_Pattern_Syntax,
                               POP_PROP, UNICODE_PROP_Pattern_White_Space,
                               POP_UNION,
                               POP_INVERT,
                               POP_INTER,
                               POP_END);
        break;
    case UNICODE_PROP_ID_Continue:
        returnValue = unicodePropertyOperations(cr,
                               POP_GC, M(Lu) | M(Ll) | M(Lt) | M(Lm) | M(Lo) | M(Nl) |
                               M(Mn) | M(Mc) | M(Nd) | M(Pc),
                               POP_PROP, UNICODE_PROP_Other_ID_Start,
                               POP_UNION,
                               POP_PROP, UNICODE_PROP_Other_ID_Continue,
                               POP_UNION,
                               POP_PROP, UNICODE_PROP_Pattern_Syntax,
                               POP_PROP, UNICODE_PROP_Pattern_White_Space,
                               POP_UNION,
                               POP_INVERT,
                               POP_INTER,
                               POP_END);
        break;
    case UNICODE_PROP_Case_Ignorable:
        returnValue = unicodePropertyOperations(cr,
                               POP_GC, M(Mn) | M(Cf) | M(Lm) | M(Sk),
                               POP_PROP, UNICODE_PROP_Case_Ignorable1,
                               POP_XOR,
                               POP_END);
        break;
#else
        /* we use the existing tables */
    case UNICODE_PROP_ID_Continue:
        returnValue = unicodePropertyOperations(cr,
                               POP_PROP, UNICODE_PROP_ID_Start,
                               POP_PROP, UNICODE_PROP_ID_Continue1,
                               POP_XOR,
                               POP_END);
        break;
#endif
    default:
        if (propertyIndex >= countof(unicode_prop_table))
            return -2;
        returnValue = unicodeProp1(cr, propertyIndex);
        break;
    }
    return returnValue;
}

#endif /* CONFIG_ALL_UNICODE */

/*---- lre codepoint categorizing functions ----*/

#define S  UNICODE_C_SPACE
#define D  UNICODE_C_DIGIT
#define X  UNICODE_C_XDIGIT
#define U  UNICODE_C_UPPER
#define L  UNICODE_C_LOWER
#define _  UNICODE_C_UNDER
#define d  UNICODE_C_DOLLAR

uint8_t const lreCtypeBits[256] = {
    0, 0, 0, 0, 0, 0, 0, 0,
    0, S, S, S, S, S, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,

    S, 0, 0, 0, d, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    X|D, X|D, X|D, X|D, X|D, X|D, X|D, X|D,
    X|D, X|D, 0, 0, 0, 0, 0, 0,

    0, X|U, X|U, X|U, X|U, X|U, X|U, U,
    U, U, U, U, U, U, U, U,
    U, U, U, U, U, U, U, U,
    U, U, U, 0, 0, 0, 0, _,

    0, X|L, X|L, X|L, X|L, X|L, X|L, L,
    L, L, L, L, L, L, L, L,
    L, L, L, L, L, L, L, L,
    L, L, L, 0, 0, 0, 0, 0,

    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,

    S, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,

    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,

    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
};

#undef S
#undef D
#undef X
#undef U
#undef L
#undef _
#undef d

/* code point ranges for Zs,Zl or Zp property */
static const uint16_t charRangeS[] = {
    10,
    0x0009, 0x000D + 1,
    0x0020, 0x0020 + 1,
    0x00A0, 0x00A0 + 1,
    0x1680, 0x1680 + 1,
    0x2000, 0x200A + 1,
    /* 2028;LINE SEPARATOR;Zl;0;WS;;;;;N;;;;; */
    /* 2029;PARAGRAPH SEPARATOR;Zp;0;B;;;;;N;;;;; */
    0x2028, 0x2029 + 1,
    0x202F, 0x202F + 1,
    0x205F, 0x205F + 1,
    0x3000, 0x3000 + 1,
    /* FEFF;ZERO WIDTH NO-BREAK SPACE;Cf;0;BN;;;;;N;BYTE ORDER MARK;;;; */
    0xFEFF, 0xFEFF + 1,
};

BOOL lreIsSpaceNonAscii(uint32_t c)
{
    size_t i, n;

    n = countof(charRangeS);
    for(i = 5; i < n; i += 2) {
        uint32_t low = charRangeS[i];
        uint32_t high = charRangeS[i + 1];
        if (c < low)
            return FALSE;
        if (c < high)
            return TRUE;
    }
    return FALSE;
}

#define SEQ_MAX_LEN 16

static int unicodeSequenceProp1(int seqPropertyIndex, UnicodeSequencePropCB *cb, void *opaque,
                                  CharRange *cr)
{
    int i, c, j;
    uint32_t seq[SEQ_MAX_LEN];
    
    switch(seqPropertyIndex) {
    case UNICODE_SEQUENCE_PROP_Basic_Emoji:
        if (unicodeProp1(cr, UNICODE_PROP_Basic_Emoji1) < 0)
            return -1;
        for(i = 0; i < cr->length; i += 2) {
            for(c = cr->points[i]; c < cr->points[i + 1]; c++) {
                seq[0] = c;
                cb(opaque, seq, 1);
            }
        }

        cr->length = 0;

        if (unicodeProp1(cr, UNICODE_PROP_Basic_Emoji2) < 0)
            return -1;
        for(i = 0; i < cr->length; i += 2) {
            for(c = cr->points[i]; c < cr->points[i + 1]; c++) {
                seq[0] = c;
                seq[1] = 0xfe0f;
                cb(opaque, seq, 2);
            }
        }

        break;
    case UNICODE_SEQUENCE_PROP_RGI_Emoji_Modifier_Sequence:
        if (unicodeProp1(cr, UNICODE_PROP_Emoji_Modifier_Base) < 0)
            return -1;
        for(i = 0; i < cr->length; i += 2) {
            for(c = cr->points[i]; c < cr->points[i + 1]; c++) {
                for(j = 0; j < 5; j++) {
                    seq[0] = c;
                    seq[1] = 0x1f3fb + j;
                    cb(opaque, seq, 2);
                }
            }
        }
        break;
    case UNICODE_SEQUENCE_PROP_RGI_Emoji_Flag_Sequence:
        if (unicodeProp1(cr, UNICODE_PROP_RGI_Emoji_Flag_Sequence) < 0)
            return -1;
        for(i = 0; i < cr->length; i += 2) {
            for(c = cr->points[i]; c < cr->points[i + 1]; c++) {
                int c0, c1;
                c0 = c / 26;
                c1 = c % 26;
                seq[0] = 0x1F1E6 + c0;
                seq[1] = 0x1F1E6 + c1;
                cb(opaque, seq, 2);
            }
        }
        break;
    case UNICODE_SEQUENCE_PROP_RGI_Emoji_ZWJ_Sequence:
        {
            int length, code, pres, k, mod, modCount, modPosition[2], hourCyclePosition, nMod, nHourCycle, mod1;
            int modIndex, hourCycleIndex, i0, i1;
            const uint8_t *tab = unicode_rgi_emoji_zwj_sequence;
            
            for(i = 0; i < countof(unicode_rgi_emoji_zwj_sequence);) {
                length = tab[i++];
                k = 0;
                mod = 0;
                modCount = 0;
                hourCyclePosition = -1;
                for(j = 0; j < length; j++) {
                    code = tab[i++];
                    code |= tab[i++] << 8;
                    pres = code >> 15;
                    mod1 = (code >> 13) & 3;
                    code &= 0x1fff;
                    if (code < 0x1000) {
                        c = code + 0x2000;
                    } else {
                        c = 0x1f000 + (code - 0x1000);
                    }
                    if (c == 0x1f9b0)
                        hourCyclePosition = k;
                    seq[k++] = c;
                    if (mod1 != 0) {
                        assert(modCount < 2);
                        mod = mod1;
                        modPosition[modCount++] = k;
                        seq[k++] = 0; /* will be filled later */
                    }
                    if (pres) {
                        seq[k++] = 0xfe0f;
                    }
                    if (j < length - 1) {
                        seq[k++] = 0x200d;
                    }
                }

                /* genrate all the variants */
                switch(mod) {
                case 1:
                    nMod = 5;
                    break;
                case 2:
                    nMod = 25;
                    break;
                case 3:
                    nMod = 20;
                    break;
                default:
                    nMod = 1;
                    break;
                }
                if (hourCyclePosition >= 0)
                    nHourCycle = 4;
                else
                    nHourCycle = 1;
                for(hourCycleIndex = 0; hourCycleIndex < nHourCycle; hourCycleIndex++) {
                    for(modIndex = 0; modIndex < nMod; modIndex++) {
                        if (hourCyclePosition >= 0)
                            seq[hourCyclePosition] = 0x1f9b0 + hourCycleIndex;
                        
                        switch(mod) {
                        case 1:
                            seq[modPosition[0]] = 0x1f3fb + modIndex;
                            break;
                        case 2:
                        case 3:
                            i0 = modIndex / 5;
                            i1 = modIndex % 5;
                            /* avoid identical values */
                            if (mod == 3 && i0 >= i1)
                                i0++;
                            seq[modPosition[0]] = 0x1f3fb + i0;
                            seq[modPosition[1]] = 0x1f3fb + i1;
                            break;
                        default:
                            break;
                        }
#if 0
                        for(j = 0; j < k; j++)
                            printf(" %04x", seq[j]);
                        printf("\n");
#endif                
                        cb(opaque, seq, k);
                    }
                }
            }
        }
        break;
    case UNICODE_SEQUENCE_PROP_RGI_Emoji_Tag_Sequence:
        {
            for(i = 0; i < countof(unicode_rgi_emoji_tag_sequence);) {
                j = 0;
                seq[j++] = 0x1F3F4;
                for(;;) {
                    c = unicode_rgi_emoji_tag_sequence[i++];
                    if (c == 0x00)
                        break;
                    seq[j++] = 0xe0000 + c;
                }
                seq[j++] = 0xe007f;
                cb(opaque, seq, j);
            }
        }
        break;
    case UNICODE_SEQUENCE_PROP_Emoji_Keycap_Sequence:
        if (unicodeProp1(cr, UNICODE_PROP_Emoji_Keycap_Sequence) < 0)
            return -1;
        for(i = 0; i < cr->length; i += 2) {
            for(c = cr->points[i]; c < cr->points[i + 1]; c++) {
                seq[0] = c;
                seq[1] = 0xfe0f;
                seq[2] = 0x20e3;
                cb(opaque, seq, 3);
            }
        }
        break;
    case UNICODE_SEQUENCE_PROP_RGI_Emoji:
        /* all prevous sequences */
        for(i = UNICODE_SEQUENCE_PROP_Basic_Emoji; i <= UNICODE_SEQUENCE_PROP_RGI_Emoji_ZWJ_Sequence; i++) {
            int returnValue;
            returnValue = unicodeSequenceProp1(i, cb, opaque, cr);
            if (returnValue < 0)
                return returnValue;
            cr->length = 0;
        }
        break;
    default:
        return -2;
    }
    return 0;
}

/* build a unicode sequence property */
/* return -2 if not found, -1 if other error. 'cr' is used as temporary memory. */
int unicodeSequenceProperty(const char *prop_name, UnicodeSequencePropCB *cb, void *opaque,
                          CharRange *cr)
{
    int seqPropertyIndex;
    seqPropertyIndex = unicodeFindName(unicode_sequence_prop_name_table, prop_name);
    if (seqPropertyIndex < 0)
        return -2;
    return unicodeSequenceProp1(seqPropertyIndex, cb, opaque, cr);
}
