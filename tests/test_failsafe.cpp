/* The engine never aborts: out of range accesses and broken invariants are
   counted and answered with a harmless value. */
#define JS_HOST_BUILD 1
#include <stdio.h>
#include "internal.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

int main()
{
    /* spans */
    uint8_t buf[4] = {1, 2, 3, 4};
    Span<uint8_t> s(buf, 4);
    unsigned long v0 = span_violation_count();
    CHECK(s[3] == 4);
    CHECK(span_violation_count() == v0);
    s[7] = 9;                      /* write goes to a scratch element */
    CHECK(buf[3] == 4);
    CHECK(s[100] == 0);
    CHECK(span_violation_count() == v0 + 2);
    CHECK(s.subspan(5).size() == 0);
    CHECK(s.subspan(2, 5).size() == 0);
    CHECK(s.subspan(1, 3).size() == 3);
    CHECK(span_violation_count() == v0 + 4);

    ByteSpan b(buf, 4);
    CHECK(span_get_u32(b, 0) != 0);
    CHECK(span_get_u32(b, 1) == 0);
    CHECK(span_get_u16(b, 3) == 0);
    span_put_u32(Span<uint8_t>(buf, 4), 2, 0xffffffffu);
    CHECK(buf[2] == 3 && buf[3] == 4);
    CHECK(span_violation_count() == v0 + 7);

    /* pc_offset */
    JSFunctionBytecode fb;
    memset(&fb, 0, sizeof(fb));
    uint8_t code[8] = {0};
    fb.byte_code_buf = code;
    fb.byte_code_len = 8;
    CHECK(fb.pc_offset(code) == 0);
    CHECK(fb.pc_offset(code + 8) == 8);
    CHECK(fb.pc_offset(code + 9) == -1);
    CHECK(fb.pc_offset(code - 1) == -1);

    /* assert */
    unsigned long a0 = js_assert_failure_count();
    assert(1 == 1);
    CHECK(js_assert_failure_count() == a0);
    assert(1 == 2);
    CHECK(js_assert_failure_count() == a0 + 1);
    CHECK(js_assert_first_failure()[0] != 0);

    printf("failsafe %s\n", failures ? "FAILED" : "OK");
    /* the counters are expected to be non zero here */
    return failures != 0;
}
