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

namespace jsAssertDetail {
inline unsigned long &failures() { static unsigned long n; return n; }
inline char *firstText() { static char buffer[256]; return buffer; }
}

/* number of asserts that did not hold since the process started */
inline unsigned long jsAssertFailureCount() { return jsAssertDetail::failures(); }
/* "file:line: expression" of the first one, "" if none */
inline const char *jsAssertFirstFailure() { return jsAssertDetail::firstText(); }

inline bool jsAssertFailed(const char *expression, const char *file, int line)
{
    if (jsAssertDetail::failures()++ == 0)
        snprintf(jsAssertDetail::firstText(), 256, "%s:%d: %s", file, line, expression);
    return false;
}

#undef assert
#ifdef NDEBUG
#define assert(c) ((void)0)
#else
#define assert(c) ((void)((c) || jsAssertFailed(#c, __FILE__, __LINE__)))
#endif

#endif /* __cplusplus */

#endif /* JSASSERT_H */
