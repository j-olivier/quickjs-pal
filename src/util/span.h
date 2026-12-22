/*
 * Bounds checked views over memory.
 *
 * Span<T> is a pointer and a length that always travel together: an
 * out of range access never touches memory past the end and never aborts.
 * It is counted (span_violation_count()) and answered with a harmless value:
 * a scratch element for operator[], an empty span for subspan, 0 for a read
 * and nothing for a write.
 * ByteReader is a cursor over a read-only byte span, used to decode
 * untrusted data (serialized bytecode); every read returns an error
 * instead of running off the end of the buffer.
 */
#ifndef SPAN_H
#define SPAN_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <type_traits>

#ifdef __cplusplus

namespace span_detail {
inline unsigned long &violations() { static unsigned long n; return n; }
inline void violation() { violations()++; }
/* where an out of range element access lands */
template <class T> T &sink() { static typename std::remove_const<T>::type s = {}; s = {}; return s; }
}

/* number of out of range accesses answered so far (a host may poll it) */
inline unsigned long span_violation_count() { return span_detail::violations(); }

template <class T>
class Span {
public:
    constexpr Span() : p_(nullptr), n_(0) {}
    constexpr Span(T *p, size_t n) : p_(p), n_(n) {}
    /* Span<U> converts to Span<const U> */
    template <class U>
    constexpr Span(const Span<U> &o) : p_(o.data()), n_(o.size()) {}

    constexpr T *data() const { return p_; }
    constexpr size_t size() const { return n_; }
    constexpr bool empty() const { return n_ == 0; }
    constexpr T *begin() const { return p_; }
    constexpr T *end() const { return p_ + n_; }

    T &operator[](size_t i) const {
        if (i >= n_) {
            span_detail::violation();
            return span_detail::sink<T>();
        }
        return p_[i];
    }

    /* the sub range [off, off + count) */
    Span subspan(size_t off, size_t count) const {
        if (off > n_ || count > n_ - off) {
            span_detail::violation();
            return Span();
        }
        return Span(p_ + off, count);
    }
    /* everything from off to the end */
    Span subspan(size_t off) const {
        if (off > n_) {
            span_detail::violation();
            return Span();
        }
        return Span(p_ + off, n_ - off);
    }

private:
    T *p_;
    size_t n_;
};

typedef Span<const uint8_t> ByteSpan;

class ByteReader {
public:
    ByteReader() : pos_(0) {}
    explicit ByteReader(ByteSpan buf) : buf_(buf), pos_(0) {}

    size_t pos() const { return pos_; }
    size_t remaining() const { return buf_.size() - pos_; }
    ByteSpan buffer() const { return buf_; }
    /* the bytes that are not consumed yet */
    ByteSpan rest() const { return buf_.subspan(pos_); }

    /* the serialized format is little endian. Each function returns false, without consuming anything, if the
       buffer is too short */
    bool read_u8(uint8_t *pval) {
        if (remaining() < 1) { *pval = 0; return false; }
        *pval = buf_[pos_++];
        return true;
    }
    bool read_u16(uint16_t *pval) {
        uint8_t b[2];
        if (!read_bytes(b, 2)) { *pval = 0; return false; }
        *pval = (uint16_t)(b[1] << 8 | b[0]);
        return true;
    }
    bool read_u32(uint32_t *pval) {
        uint8_t b[4];
        if (!read_bytes(b, 4)) { *pval = 0; return false; }
        uint32_t v = 0;
        for (int i = 0; i < 4; i++)
            v |= (uint32_t)b[i] << (8 * i);
        *pval = v;
        return true;
    }
    bool read_u64(uint64_t *pval) {
        uint8_t b[8];
        if (!read_bytes(b, 8)) { *pval = 0; return false; }
        uint64_t v = 0;
        for (int i = 0; i < 8; i++)
            v |= (uint64_t)b[i] << (8 * i);
        *pval = v;
        return true;
    }
    /* copy n bytes to dst */
    bool read_bytes(void *dst, size_t n) {
        if (remaining() < n) return false;
        if (n)
            memcpy(dst, buf_.data() + pos_, n);
        pos_ += n;
        return true;
    }
    /* borrow the next n bytes (no copy) */
    bool take(size_t n, ByteSpan *out) {
        if (remaining() < n) { *out = ByteSpan(); return false; }
        *out = buf_.subspan(pos_, n);
        pos_ += n;
        return true;
    }
    /* consume n bytes that were decoded by the caller from rest() */
    bool skip(size_t n) {
        if (remaining() < n) return false;
        pos_ += n;
        return true;
    }

private:
    ByteSpan buf_;
    size_t pos_;
};

/* Native endian accessors for in-memory bytecode: the access at pos must lie
   inside the span, otherwise the access is counted and reads give 0. */
static inline uint16_t span_get_u16(ByteSpan b, size_t pos) {
    if (pos > b.size() || b.size() - pos < 2) { span_detail::violation(); return 0; }
    uint16_t v; memcpy(&v, b.data() + pos, 2); return v;
}
static inline uint32_t span_get_u32(ByteSpan b, size_t pos) {
    if (pos > b.size() || b.size() - pos < 4) { span_detail::violation(); return 0; }
    uint32_t v; memcpy(&v, b.data() + pos, 4); return v;
}
static inline int32_t span_get_i32(ByteSpan b, size_t pos) { return (int32_t)span_get_u32(b, pos); }
static inline void span_put_u16(Span<uint8_t> b, size_t pos, uint16_t v) {
    if (pos > b.size() || b.size() - pos < 2) { span_detail::violation(); return; }
    memcpy(b.data() + pos, &v, 2);
}
static inline void span_put_u32(Span<uint8_t> b, size_t pos, uint32_t v) {
    if (pos > b.size() || b.size() - pos < 4) { span_detail::violation(); return; }
    memcpy(b.data() + pos, &v, 4);
}

#endif /* __cplusplus */

#endif /* SPAN_H */
