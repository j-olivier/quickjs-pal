/*
 * C utilities
 *
 * Copyright (c) 2017 Fabrice Bellard
 * Copyright (c) 2018 Charlie Gordon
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

#include "util/cutils.h"

void pstrcpy(char *buffer, int buf_size, const char *str)
{
    int c;
    char *q = buffer;

    if (buf_size <= 0)
        return;

    for(;;) {
        c = *str++;
        if (c == 0 || q >= buffer + buf_size - 1)
            break;
        *q++ = c;
    }
    *q = '\0';
}

/* strcat and truncate. */
char *pstrcat(char *buffer, int buf_size, const char *s)
{
    int length;
    length = strlen(buffer);
    if (length < buf_size)
        pstrcpy(buffer + length, buf_size - length, s);
    return buffer;
}

int strstart(const char *str, const char *value, const char **pointer)
{
    const char *p, *q;
    p = str;
    q = value;
    while (*q != '\0') {
        if (*p != *q)
            return 0;
        p++;
        q++;
    }
    if (pointer)
        *pointer = p;
    return 1;
}

int hasSuffix(const char *str, const char *suffix)
{
    size_t length = strlen(str);
    size_t slen = strlen(suffix);
    return (length >= slen && !memcmp(str + length - slen, suffix, slen));
}

/* Dynamic buffer package */

static void *dynamicBufferDefaultReallocate(void *opaque, void *pointer, size_t size)
{
    return realloc(pointer, size);
}

void dynamicBufferInit2(DynBuf *s, void *opaque, DynBufReallocFunc *reallocateFunction)
{
    memset(s, 0, sizeof(*s));
    if (!reallocateFunction)
        reallocateFunction = dynamicBufferDefaultReallocate;
    s->opaque = opaque;
    s->reallocateFunction = reallocateFunction;
}

void dynamicBufferInitialize(DynBuf *s)
{
    dynamicBufferInit2(s, NULL, NULL);
}

/* Try to allocate 'len' more bytes. return < 0 if error */
int dynamicBufferClaim(DynBuf *s, size_t length)
{
    size_t new_size, size;
    uint8_t *newBuffer;
    new_size = s->size + length;
    if (new_size < length)
        return -1; /* overflow case */
    if (new_size > s->allocatedSize) {
        if (s->error)
            return -1;
        size = s->allocatedSize + (s->allocatedSize / 2);
        if (size < s->allocatedSize)
            return -1; /* overflow case */
        if (size > new_size)
            new_size = size;
        newBuffer = (uint8_t*)s->reallocateFunction(s->opaque, s->buffer, new_size);
        if (!newBuffer) {
            s->error = TRUE;
            return -1;
        }
        s->buffer = newBuffer;
        s->allocatedSize = new_size;
    }
    return 0;
}

int dynamicBufferPut(DynBuf *s, const uint8_t *data, size_t length)
{
    if (unlikely((s->allocatedSize - s->size) < length)) {
        if (dynamicBufferClaim(s, length))
            return -1;
    }
    memcpyNoUb(s->buffer + s->size, data, length);
    s->size += length;
    return 0;
}

int dynamicBufferPutSelf(DynBuf *s, size_t offset, size_t length)
{
    if (unlikely((s->allocatedSize - s->size) < length)) {
        if (dynamicBufferClaim(s, length))
            return -1;
    }
    memcpy(s->buffer + s->size, s->buffer + offset, length);
    s->size += length;
    return 0;
}

int __dbuf_putc(DynBuf *s, uint8_t c)
{
    return dynamicBufferPut(s, &c, 1);
}

int __dbuf_put_u16(DynBuf *s, uint16_t value)
{
    return dynamicBufferPut(s, (uint8_t *)&value, 2);
}

int __dbuf_put_u32(DynBuf *s, uint32_t value)
{
    return dynamicBufferPut(s, (uint8_t *)&value, 4);
}

int __dbuf_put_u64(DynBuf *s, uint64_t value)
{
    return dynamicBufferPut(s, (uint8_t *)&value, 8);
}

int dynamicBufferPutstr(DynBuf *s, const char *str)
{
    return dynamicBufferPut(s, (const uint8_t *)str, strlen(str));
}

int __attribute__((format(printf, 2, 3))) dynamicBufferPrintf(DynBuf *s,
                                                      const char *format, ...)
{
    va_list ap;
    char buffer[128];
    int length;

    va_start(ap, format);
    length = vsnprintf(buffer, sizeof(buffer), format, ap);
    va_end(ap);
    if (length < 0)
        return -1;
    if (length < sizeof(buffer)) {
        /* fast case */
        return dynamicBufferPut(s, (uint8_t *)buffer, length);
    } else {
        if (dynamicBufferClaim(s, length + 1))
            return -1;
        va_start(ap, format);
        vsnprintf((char *)(s->buffer + s->size), s->allocatedSize - s->size,
                  format, ap);
        va_end(ap);
        s->size += length;
    }
    return 0;
}

void dynamicBufferFree(DynBuf *s)
{
    /* we test s->buf as a fail safe to avoid crashing if dbuf_free()
       is called twice */
    if (s->buffer) {
        s->reallocateFunction(s->opaque, s->buffer, 0);
    }
    memset(s, 0, sizeof(*s));
}

/* Note: at most 31 bits are encoded. At most UTF8_CHAR_LEN_MAX bytes
   are output. */
int unicodeToUtf8(uint8_t *buffer, unsigned int c)
{
    uint8_t *q = buffer;

    if (c < 0x80) {
        *q++ = c;
    } else {
        if (c < 0x800) {
            *q++ = (c >> 6) | 0xc0;
        } else {
            if (c < 0x10000) {
                *q++ = (c >> 12) | 0xe0;
            } else {
                if (c < 0x00200000) {
                    *q++ = (c >> 18) | 0xf0;
                } else {
                    if (c < 0x04000000) {
                        *q++ = (c >> 24) | 0xf8;
                    } else if (c < 0x80000000) {
                        *q++ = (c >> 30) | 0xfc;
                        *q++ = ((c >> 24) & 0x3f) | 0x80;
                    } else {
                        return 0;
                    }
                    *q++ = ((c >> 18) & 0x3f) | 0x80;
                }
                *q++ = ((c >> 12) & 0x3f) | 0x80;
            }
            *q++ = ((c >> 6) & 0x3f) | 0x80;
        }
        *q++ = (c & 0x3f) | 0x80;
    }
    return q - buffer;
}

static const unsigned int utf8MinimumCode[5] = {
    0x80, 0x800, 0x10000, 0x00200000, 0x04000000,
};

static const unsigned char utf8FirstCodeMask[5] = {
    0x1f, 0xf, 0x7, 0x3, 0x1,
};

/* return -1 if error. *pp is not updated in this case. max_len must
   be >= 1. The maximum length for a UTF8 byte sequence is 6 bytes. */
int unicodeFromUtf8(const uint8_t *p, int max_len, const uint8_t **pp)
{
    int l, c, b, i;

    c = *p++;
    if (c < 0x80) {
        *pp = p;
        return c;
    }
    switch(c) {
    case 0xc0: case 0xc1: case 0xc2: case 0xc3:
    case 0xc4: case 0xc5: case 0xc6: case 0xc7:
    case 0xc8: case 0xc9: case 0xca: case 0xcb:
    case 0xcc: case 0xcd: case 0xce: case 0xcf:
    case 0xd0: case 0xd1: case 0xd2: case 0xd3:
    case 0xd4: case 0xd5: case 0xd6: case 0xd7:
    case 0xd8: case 0xd9: case 0xda: case 0xdb:
    case 0xdc: case 0xdd: case 0xde: case 0xdf:
        l = 1;
        break;
    case 0xe0: case 0xe1: case 0xe2: case 0xe3:
    case 0xe4: case 0xe5: case 0xe6: case 0xe7:
    case 0xe8: case 0xe9: case 0xea: case 0xeb:
    case 0xec: case 0xed: case 0xee: case 0xef:
        l = 2;
        break;
    case 0xf0: case 0xf1: case 0xf2: case 0xf3:
    case 0xf4: case 0xf5: case 0xf6: case 0xf7:
        l = 3;
        break;
    case 0xf8: case 0xf9: case 0xfa: case 0xfb:
        l = 4;
        break;
    case 0xfc: case 0xfd:
        l = 5;
        break;
    default:
        return -1;
    }
    /* check that we have enough characters */
    if (l > (max_len - 1))
        return -1;
    c &= utf8FirstCodeMask[l - 1];
    for(i = 0; i < l; i++) {
        b = *p++;
        if (b < 0x80 || b >= 0xc0)
            return -1;
        c = (c << 6) | (b & 0x3f);
    }
    if (c < utf8MinimumCode[l - 1])
        return -1;
    *pp = p;
    return c;
}

#if 0

#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)

static void *rqsortArgument;
static int (*rqsortCompare)(const void *, const void *, void *);

static int rqsortCmp2(const void *p1, const void *p2)
{
    return rqsortCompare(p1, p2, rqsortArgument);
}

/* not reentrant, but not needed with emscripten */
void rqsort(void *base, size_t nmemb, size_t size,
            int (*cmp)(const void *, const void *, void *),
            void *argument)
{
    rqsortArgument = argument;
    rqsortCompare = cmp;
    qsort(base, nmemb, size, rqsortCmp2);
}

#endif

#else

typedef void (*exchangeF)(void *a, void *b, size_t size);
typedef int (*compareF)(const void *, const void *, void *opaque);

static void exchangeBytes(void *a, void *b, size_t size) {
    uint8_t *ap = (uint8_t *)a;
    uint8_t *bp = (uint8_t *)b;

    while (size-- != 0) {
        uint8_t t = *ap;
        *ap++ = *bp;
        *bp++ = t;
    }
}

static void exchangeOneByte(void *a, void *b, size_t size) {
    uint8_t *ap = (uint8_t *)a;
    uint8_t *bp = (uint8_t *)b;
    uint8_t t = *ap;
    *ap = *bp;
    *bp = t;
}

static void exchangeInt16s(void *a, void *b, size_t size) {
    uint16_t *ap = (uint16_t *)a;
    uint16_t *bp = (uint16_t *)b;

    for (size /= sizeof(uint16_t); size-- != 0;) {
        uint16_t t = *ap;
        *ap++ = *bp;
        *bp++ = t;
    }
}

static void exchangeOneInt16(void *a, void *b, size_t size) {
    uint16_t *ap = (uint16_t *)a;
    uint16_t *bp = (uint16_t *)b;
    uint16_t t = *ap;
    *ap = *bp;
    *bp = t;
}

static void exchangeInt32s(void *a, void *b, size_t size) {
    uint32_t *ap = (uint32_t *)a;
    uint32_t *bp = (uint32_t *)b;

    for (size /= sizeof(uint32_t); size-- != 0;) {
        uint32_t t = *ap;
        *ap++ = *bp;
        *bp++ = t;
    }
}

static void exchangeOneInt32(void *a, void *b, size_t size) {
    uint32_t *ap = (uint32_t *)a;
    uint32_t *bp = (uint32_t *)b;
    uint32_t t = *ap;
    *ap = *bp;
    *bp = t;
}

static void exchangeInt64s(void *a, void *b, size_t size) {
    uint64_t *ap = (uint64_t *)a;
    uint64_t *bp = (uint64_t *)b;

    for (size /= sizeof(uint64_t); size-- != 0;) {
        uint64_t t = *ap;
        *ap++ = *bp;
        *bp++ = t;
    }
}

static void exchangeOneInt64(void *a, void *b, size_t size) {
    uint64_t *ap = (uint64_t *)a;
    uint64_t *bp = (uint64_t *)b;
    uint64_t t = *ap;
    *ap = *bp;
    *bp = t;
}

static void exchangeInt128s(void *a, void *b, size_t size) {
    uint64_t *ap = (uint64_t *)a;
    uint64_t *bp = (uint64_t *)b;

    for (size /= sizeof(uint64_t) * 2; size-- != 0; ap += 2, bp += 2) {
        uint64_t t = ap[0];
        uint64_t u = ap[1];
        ap[0] = bp[0];
        ap[1] = bp[1];
        bp[0] = t;
        bp[1] = u;
    }
}

static void exchangeOneInt128(void *a, void *b, size_t size) {
    uint64_t *ap = (uint64_t *)a;
    uint64_t *bp = (uint64_t *)b;
    uint64_t t = ap[0];
    uint64_t u = ap[1];
    ap[0] = bp[0];
    ap[1] = bp[1];
    bp[0] = t;
    bp[1] = u;
}

static inline exchangeF exchangeFunction(const void *base, size_t size) {
    switch (((uintptr_t)base | (uintptr_t)size) & 15) {
    case 0:
        if (size == sizeof(uint64_t) * 2)
            return exchangeOneInt128;
        else
            return exchangeInt128s;
    case 8:
        if (size == sizeof(uint64_t))
            return exchangeOneInt64;
        else
            return exchangeInt64s;
    case 4:
    case 12:
        if (size == sizeof(uint32_t))
            return exchangeOneInt32;
        else
            return exchangeInt32s;
    case 2:
    case 6:
    case 10:
    case 14:
        if (size == sizeof(uint16_t))
            return exchangeOneInt16;
        else
            return exchangeInt16s;
    default:
        if (size == 1)
            return exchangeOneByte;
        else
            return exchangeBytes;
    }
}

static void heapsortx(void *base, size_t nmemb, size_t size, compareF cmp, void *opaque)
{
    uint8_t *basep = (uint8_t *)base;
    size_t i, n, c, r;
    exchangeF swap = exchangeFunction(base, size);

    if (nmemb > 1) {
        i = (nmemb / 2) * size;
        n = nmemb * size;

        while (i > 0) {
            i -= size;
            for (r = i; (c = r * 2 + size) < n; r = c) {
                if (c < n - size && cmp(basep + c, basep + c + size, opaque) <= 0)
                    c += size;
                if (cmp(basep + r, basep + c, opaque) > 0)
                    break;
                swap(basep + r, basep + c, size);
            }
        }
        for (i = n - size; i > 0; i -= size) {
            swap(basep, basep + i, size);

            for (r = 0; (c = r * 2 + size) < i; r = c) {
                if (c < i - size && cmp(basep + c, basep + c + size, opaque) <= 0)
                    c += size;
                if (cmp(basep + r, basep + c, opaque) > 0)
                    break;
                swap(basep + r, basep + c, size);
            }
        }
    }
}

static inline void *med3(void *a, void *b, void *c, compareF cmp, void *opaque)
{
    return cmp(a, b, opaque) < 0 ?
        (cmp(b, c, opaque) < 0 ? b : (cmp(a, c, opaque) < 0 ? c : a )) :
        (cmp(b, c, opaque) > 0 ? b : (cmp(a, c, opaque) < 0 ? a : c ));
}

/* pointer based version with local stack and insertion sort threshhold */
void rqsort(void *base, size_t nmemb, size_t size, compareF cmp, void *opaque)
{
    struct { uint8_t *base; size_t count; int depth; } stack[50], *stackPointer = stack;
    uint8_t *pointer, *pi, *pj, *plt, *pgt, *top, *m;
    size_t m4, i, lt, gt, span, span2;
    int c, depth;
    exchangeF swap = exchangeFunction(base, size);
    exchangeF swapBlock = exchangeFunction(base, size | 128);

    if (nmemb < 2 || size <= 0)
        return;

    stackPointer->base = (uint8_t *)base;
    stackPointer->count = nmemb;
    stackPointer->depth = 0;
    stackPointer++;

    while (stackPointer > stack) {
        stackPointer--;
        pointer = stackPointer->base;
        nmemb = stackPointer->count;
        depth = stackPointer->depth;

        while (nmemb > 6) {
            if (++depth > 50) {
                /* depth check to ensure worst case logarithmic time */
                heapsortx(pointer, nmemb, size, cmp, opaque);
                nmemb = 0;
                break;
            }
            /* select median of 3 from 1/4, 1/2, 3/4 positions */
            /* should use median of 5 or 9? */
            m4 = (nmemb >> 2) * size;
            m = (uint8_t*)med3(pointer + m4, pointer + 2 * m4, pointer + 3 * m4, cmp, opaque);
            swap(pointer, m, size);  /* move the pivot to the start or the array */
            i = lt = 1;
            pi = plt = pointer + size;
            gt = nmemb;
            pj = pgt = top = pointer + nmemb * size;
            for (;;) {
                while (pi < pj && (c = cmp(pointer, pi, opaque)) >= 0) {
                    if (c == 0) {
                        swap(plt, pi, size);
                        lt++;
                        plt += size;
                    }
                    i++;
                    pi += size;
                }
                while (pi < (pj -= size) && (c = cmp(pointer, pj, opaque)) <= 0) {
                    if (c == 0) {
                        gt--;
                        pgt -= size;
                        swap(pgt, pj, size);
                    }
                }
                if (pi >= pj)
                    break;
                swap(pi, pj, size);
                i++;
                pi += size;
            }
            /* array has 4 parts:
             * from 0 to lt excluded: elements identical to pivot
             * from lt to pi excluded: elements smaller than pivot
             * from pi to gt excluded: elements greater than pivot
             * from gt to n excluded: elements identical to pivot
             */
            /* move elements identical to pivot in the middle of the array: */
            /* swap values in ranges [0..lt[ and [i-lt..i[
               swapping the smallest span between lt and i-lt is sufficient
             */
            span = plt - pointer;
            span2 = pi - plt;
            lt = i - lt;
            if (span > span2)
                span = span2;
            swapBlock(pointer, pi - span, span);
            /* swap values in ranges [gt..top[ and [i..top-(top-gt)[
               swapping the smallest span between top-gt and gt-i is sufficient
             */
            span = top - pgt;
            span2 = pgt - pi;
            pgt = top - span2;
            gt = nmemb - (gt - i);
            if (span > span2)
                span = span2;
            swapBlock(pi, top - span, span);

            /* now array has 3 parts:
             * from 0 to lt excluded: elements smaller than pivot
             * from lt to gt excluded: elements identical to pivot
             * from gt to n excluded: elements greater than pivot
             */
            /* stack the larger segment and keep processing the smaller one
               to minimize stack use for pathological distributions */
            if (lt > nmemb - gt) {
                stackPointer->base = pointer;
                stackPointer->count = lt;
                stackPointer->depth = depth;
                stackPointer++;
                pointer = pgt;
                nmemb -= gt;
            } else {
                stackPointer->base = pgt;
                stackPointer->count = nmemb - gt;
                stackPointer->depth = depth;
                stackPointer++;
                nmemb = lt;
            }
        }
        /* Use insertion sort for small fragments */
        for (pi = pointer + size, top = pointer + nmemb * size; pi < top; pi += size) {
            for (pj = pi; pj > pointer && cmp(pj - size, pj, opaque) > 0; pj -= size)
                swap(pj, pj - size, size);
        }
    }
}

#endif
