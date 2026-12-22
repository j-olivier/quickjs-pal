/*
 * Non aborting assert.
 *
 * The engine must fail gracefully and never abort, so an assert that does not
 * hold is recorded instead of ending the process: the count and the first
 * failure are kept for the host (js_assert_failure_count() and
 * js_assert_first_failure()) and the code goes on. The test tools check them
 * on exit, so a broken invariant (for instance a leaked object) still fails
 * the test run.
 */
#ifndef JSASSERT_H
#define JSASSERT_H

#include <stdio.h>

#ifdef __cplusplus

namespace js_assert_detail {
inline unsigned long &failures() { static unsigned long n; return n; }
inline char *first_text() { static char buf[256]; return buf; }
}

/* number of asserts that did not hold since the process started */
inline unsigned long js_assert_failure_count() { return js_assert_detail::failures(); }
/* "file:line: expression" of the first one, "" if none */
inline const char *js_assert_first_failure() { return js_assert_detail::first_text(); }

inline bool js_assert_failed(const char *expr, const char *file, int line)
{
    if (js_assert_detail::failures()++ == 0)
        snprintf(js_assert_detail::first_text(), 256, "%s:%d: %s", file, line, expr);
    return false;
}

#undef assert
#ifdef NDEBUG
#define assert(c) ((void)0)
#else
#define assert(c) ((void)((c) || js_assert_failed(#c, __FILE__, __LINE__)))
#endif

#endif /* __cplusplus */

#endif /* JSASSERT_H */
