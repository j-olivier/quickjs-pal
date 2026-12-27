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
#ifndef CUTILS_H
#define CUTILS_H

#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

#ifdef __cplusplus
extern "C" {
#endif

#define likely(x)       __builtin_expect(!!(x), 1)
#define unlikely(x)     __builtin_expect(!!(x), 0)
#define forceInline inline __attribute__((always_inline))
#define noInline __attribute__((noinline))
#define __maybe_unused __attribute__((unused))

#define xglue(x, y) x ## y
#define glue(x, y) xglue(x, y)
#define stringify(s)    tostring(s)
#define tostring(s)     #s

#ifndef offsetof
#define offsetof(type, field) ((size_t) &((type *)0)->field)
#endif
#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif
#ifndef containerOf
/* return the pointer of type 'type *' containing 'ptr' as field 'member' */
#define containerOf(pointer, type, member) ((type *)((uint8_t *)(pointer) - offsetof(type, member)))
#endif

#if !defined(__cplusplus) && !defined(_MSC_VER) && defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L
#define minimumLength(n)  static n
#else
#define minimumLength(n)  n
#endif

typedef int BOOL;

#ifndef FALSE
enum {
    FALSE = 0,
    TRUE = 1,
};
#endif

void pstrcpy(char *buffer, int buf_size, const char *str);
char *pstrcat(char *buffer, int buf_size, const char *s);
int strstart(const char *str, const char *value, const char **pointer);
int hasSuffix(const char *str, const char *suffix);

/* Prevent UB when n == 0 and (src == NULL or dest == NULL) */
static inline void memcpyNoUb(void *destination, const void *source, size_t n) {
    if (n)
        memcpy(destination, source, n);
}

static inline int maximumInt(int a, int b)
{
    if (a > b)
        return a;
    else
        return b;
}

static inline int minimumInt(int a, int b)
{
    if (a < b)
        return a;
    else
        return b;
}

static inline uint32_t maximumUint32(uint32_t a, uint32_t b)
{
    if (a > b)
        return a;
    else
        return b;
}

static inline uint32_t minimumUint32(uint32_t a, uint32_t b)
{
    if (a < b)
        return a;
    else
        return b;
}

static inline int64_t maximumInt64(int64_t a, int64_t b)
{
    if (a > b)
        return a;
    else
        return b;
}

static inline int64_t minimumInt64(int64_t a, int64_t b)
{
    if (a < b)
        return a;
    else
        return b;
}

/* WARNING: undefined if a = 0 */
static inline int clz32(unsigned int a)
{
    return __builtin_clz(a);
}

/* WARNING: undefined if a = 0 */
static inline int clz64(uint64_t a)
{
    return __builtin_clzll(a);
}

/* WARNING: undefined if a = 0 */
static inline int ctz32(unsigned int a)
{
    return __builtin_ctz(a);
}

/* WARNING: undefined if a = 0 */
static inline int ctz64(uint64_t a)
{
    return __builtin_ctzll(a);
}

struct __attribute__((packed)) packedU64 {
    uint64_t v;
};

struct __attribute__((packed)) packedU32 {
    uint32_t v;
};

struct __attribute__((packed)) packedU16 {
    uint16_t v;
};

static inline uint64_t getU64(const uint8_t *tab)
{
    return ((const struct packedU64 *)tab)->v;
}

static inline int64_t getI64(const uint8_t *tab)
{
    return (int64_t)((const struct packedU64 *)tab)->v;
}

static inline void putU64(uint8_t *tab, uint64_t value)
{
    ((struct packedU64 *)tab)->v = value;
}

static inline uint32_t getU32(const uint8_t *tab)
{
    return ((const struct packedU32 *)tab)->v;
}

static inline int32_t getI32(const uint8_t *tab)
{
    return (int32_t)((const struct packedU32 *)tab)->v;
}

static inline void putU32(uint8_t *tab, uint32_t value)
{
    ((struct packedU32 *)tab)->v = value;
}

static inline uint32_t getU16(const uint8_t *tab)
{
    return ((const struct packedU16 *)tab)->v;
}

static inline int32_t getI16(const uint8_t *tab)
{
    return (int16_t)((const struct packedU16 *)tab)->v;
}

static inline void putU16(uint8_t *tab, uint16_t value)
{
    ((struct packedU16 *)tab)->v = value;
}

static inline uint32_t getU8(const uint8_t *tab)
{
    return *tab;
}

static inline int32_t getI8(const uint8_t *tab)
{
    return (int8_t)*tab;
}

static inline void putU8(uint8_t *tab, uint8_t value)
{
    *tab = value;
}

#ifndef bswap16
static inline uint16_t bswap16(uint16_t x)
{
    return (x >> 8) | (x << 8);
}
#endif

#ifndef bswap32
static inline uint32_t bswap32(uint32_t v)
{
    return ((v & 0xff000000) >> 24) | ((v & 0x00ff0000) >>  8) |
        ((v & 0x0000ff00) <<  8) | ((v & 0x000000ff) << 24);
}
#endif

#ifndef bswap64
static inline uint64_t bswap64(uint64_t v)
{
    return ((v & ((uint64_t)0xff << (7 * 8))) >> (7 * 8)) |
        ((v & ((uint64_t)0xff << (6 * 8))) >> (5 * 8)) |
        ((v & ((uint64_t)0xff << (5 * 8))) >> (3 * 8)) |
        ((v & ((uint64_t)0xff << (4 * 8))) >> (1 * 8)) |
        ((v & ((uint64_t)0xff << (3 * 8))) << (1 * 8)) |
        ((v & ((uint64_t)0xff << (2 * 8))) << (3 * 8)) |
        ((v & ((uint64_t)0xff << (1 * 8))) << (5 * 8)) |
        ((v & ((uint64_t)0xff << (0 * 8))) << (7 * 8));
}
#endif

/* XXX: should take an extra argument to pass slack information to the caller */
typedef void *DynBufReallocFunc(void *opaque, void *pointer, size_t size);

typedef struct DynBuf {
    uint8_t *buffer;
    size_t size;
    size_t allocatedSize;
    BOOL error; /* true if a memory allocation error occurred */
    DynBufReallocFunc *reallocateFunction;
    void *opaque; /* for realloc_func */
} DynBuf;

void dynamicBufferInitialize(DynBuf *s);
void dynamicBufferInit2(DynBuf *s, void *opaque, DynBufReallocFunc *reallocateFunction);
int dynamicBufferClaim(DynBuf *s, size_t length);
int dynamicBufferPut(DynBuf *s, const uint8_t *data, size_t length);
int dynamicBufferPutSelf(DynBuf *s, size_t offset, size_t length);
int dynamicBufferPutstr(DynBuf *s, const char *str);
int __dbuf_putc(DynBuf *s, uint8_t c);
int __dbuf_put_u16(DynBuf *s, uint16_t value);
int __dbuf_put_u32(DynBuf *s, uint32_t value);
int __dbuf_put_u64(DynBuf *s, uint64_t value);

static inline int dynamicBufferPutc(DynBuf *s, uint8_t value)
{
    if (unlikely((s->allocatedSize - s->size) < 1)) {
        return __dbuf_putc(s, value);
    } else {
        s->buffer[s->size++] = value;
        return 0;
    }
}

static inline int dynamicBufferPutU16(DynBuf *s, uint16_t value)
{
    if (unlikely((s->allocatedSize - s->size) < 2)) {
        return __dbuf_put_u16(s, value);
    } else {
        putU16(s->buffer + s->size, value);
        s->size += 2;
        return 0;
    }
}

static inline int dynamicBufferPutU32(DynBuf *s, uint32_t value)
{
    if (unlikely((s->allocatedSize - s->size) < 4)) {
        return __dbuf_put_u32(s, value);
    } else {
        putU32(s->buffer + s->size, value);
        s->size += 4;
        return 0;
    }
}

static inline int dynamicBufferPutU64(DynBuf *s, uint64_t value)
{
    if (unlikely((s->allocatedSize - s->size) < 8)) {
        return __dbuf_put_u64(s, value);
    } else {
        putU64(s->buffer + s->size, value);
        s->size += 8;
        return 0;
    }
}

int __attribute__((format(printf, 2, 3))) dynamicBufferPrintf(DynBuf *s,
                                                      const char *format, ...);
void dynamicBufferFree(DynBuf *s);
static inline BOOL dynamicBufferError(DynBuf *s) {
    return s->error;
}
static inline void dynamicBufferSetError(DynBuf *s)
{
    s->error = TRUE;
}

#define UTF8_CHAR_LEN_MAX 6

int unicodeToUtf8(uint8_t *buffer, unsigned int c);
int unicodeFromUtf8(const uint8_t *p, int max_len, const uint8_t **pp);

static inline BOOL isSurrogate(uint32_t c)
{
    return (c >> 11) == (0xD800 >> 11); // 0xD800-0xDFFF
}

static inline BOOL isHiSurrogate(uint32_t c)
{
    return (c >> 10) == (0xD800 >> 10); // 0xD800-0xDBFF
}

static inline BOOL isLoSurrogate(uint32_t c)
{
    return (c >> 10) == (0xDC00 >> 10); // 0xDC00-0xDFFF
}

static inline uint32_t getHiSurrogate(uint32_t c)
{
    return (c >> 10) - (0x10000 >> 10) + 0xD800;
}

static inline uint32_t getLoSurrogate(uint32_t c)
{
    return (c & 0x3FF) | 0xDC00;
}

static inline uint32_t fromSurrogate(uint32_t hi, uint32_t lo)
{
    return 0x10000 + 0x400 * (hi - 0xD800) + (lo - 0xDC00);
}

static inline int fromHex(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    else if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    else if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    else
        return -1;
}

void rqsort(void *base, size_t nmemb, size_t size,
            int (*cmp)(const void *, const void *, void *),
            void *argument);

static inline uint64_t float64AsUint64(double d)
{
    union {
        double d;
        uint64_t u64;
    } u;
    u.d = d;
    return u.u64;
}

static inline double uint64AsFloat64(uint64_t u64)
{
    union {
        double d;
        uint64_t u64;
    } u;
    u.u64 = u64;
    return u.d;
}

static inline double fromfp16(uint16_t v)
{
    double d;
    uint32_t v1;
    v1 = v & 0x7fff;
    if (unlikely(v1 >= 0x7c00))
        v1 += 0x1f8000; /* NaN or infinity */
    d = uint64AsFloat64(((uint64_t)(v >> 15) << 63) | ((uint64_t)v1 << (52 - 10)));
    return d * 0x1p1008;
}

static inline uint16_t tofp16(double d)
{
    uint64_t a, addend;
    uint32_t v, sgn;
    int shift;
    
    a = float64AsUint64(d);
    sgn = a >> 63;
    a = a & 0x7fffffffffffffff;
    if (unlikely(a > 0x7ff0000000000000)) {
        /* nan */
        v = 0x7c01;
    } else if (a < 0x3f10000000000000) { /* 0x1p-14 */
        /* subnormal f16 number or zero */
        if (a <= 0x3e60000000000000) { /* 0x1p-25 */
            v = 0x0000; /* zero */
        } else {
            shift = 1051 - (a >> 52);
            a = ((uint64_t)1 << 52) | (a & (((uint64_t)1 << 52) - 1));
            addend = ((a >> shift) & 1) + (((uint64_t)1 << (shift - 1)) - 1);
            v = (a + addend) >> shift;
        }
    } else {
        /* normal number or infinity */
        a -= 0x3f00000000000000; /* adjust the exponent */
        /* round */
        addend = ((a >> (52 - 10)) & 1) + (((uint64_t)1 << (52 - 11)) - 1);
        v = (a + addend) >> (52 - 10);
        /* overflow ? */
        if (unlikely(v > 0x7c00))
            v = 0x7c00;
    }
    return v | (sgn << 15);
}

static inline int isfp16nan(uint16_t v)
{
    return (v & 0x7FFF) > 0x7C00;
}

static inline int isfp16zero(uint16_t v)
{
    return (v & 0x7FFF) == 0;
}

#ifdef __cplusplus
} /* extern "C" { */
#endif


/* Largest block the allocator accepts: anything bigger fails like an
   out of memory condition, so a size computation that saturates cannot
   wrap around into a small allocation. */
#define JS_MALLOC_MAX_SIZE ((size_t)PTRDIFF_MAX)

/* nmemb * elem_size, or SIZE_MAX (an allocation that always fails) on overflow */
static inline size_t jsArraySize(size_t nmemb, size_t elementSize)
{
    if (elementSize != 0 && nmemb > SIZE_MAX / elementSize)
        return SIZE_MAX;
    return nmemb * elementSize;
}

/* header + nmemb * elem_size, or SIZE_MAX on overflow */
static inline size_t jsFlexSize(size_t header, size_t nmemb, size_t elementSize)
{
    size_t n = jsArraySize(nmemb, elementSize);
    if (n > SIZE_MAX - header)
        return SIZE_MAX;
    return header + n;
}

#endif  /* CUTILS_H */
