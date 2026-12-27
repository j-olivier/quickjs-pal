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
    uint8_t buffer[4] = {1, 2, 3, 4};
    Span<uint8_t> s(buffer, 4);
    unsigned long v0 = spanViolationCount();
    CHECK(s[3] == 4);
    CHECK(spanViolationCount() == v0);
    s[7] = 9;                      /* write goes to a scratch element */
    CHECK(buffer[3] == 4);
    CHECK(s[100] == 0);
    CHECK(spanViolationCount() == v0 + 2);
    CHECK(s.subspan(5).size() == 0);
    CHECK(s.subspan(2, 5).size() == 0);
    CHECK(s.subspan(1, 3).size() == 3);
    CHECK(spanViolationCount() == v0 + 4);

    ByteSpan b(buffer, 4);
    CHECK(spanGetU32(b, 0) != 0);
    CHECK(spanGetU32(b, 1) == 0);
    CHECK(spanGetU16(b, 3) == 0);
    spanPutU32(Span<uint8_t>(buffer, 4), 2, 0xffffffffu);
    CHECK(buffer[2] == 3 && buffer[3] == 4);
    CHECK(spanViolationCount() == v0 + 7);

    /* pc_offset */
    JSFunctionBytecode fb;
    memset(&fb, 0, sizeof(fb));
    uint8_t code[8] = {0};
    fb.byteCodeBuffer = code;
    fb.byteCodeLength = 8;
    CHECK(fb.pc_offset(code) == 0);
    CHECK(fb.pc_offset(code + 8) == 8);
    CHECK(fb.pc_offset(code + 9) == -1);
    CHECK(fb.pc_offset(code - 1) == -1);

    /* assert */
    unsigned long a0 = jsAssertFailureCount();
    assert(1 == 1);
    CHECK(jsAssertFailureCount() == a0);
    assert(1 == 2);
    CHECK(jsAssertFailureCount() == a0 + 1);
    CHECK(jsAssertFirstFailure()[0] != 0);

    printf("failsafe %s\n", failures ? "FAILED" : "OK");
    /* the counters are expected to be non zero here */
    return failures != 0;
}
