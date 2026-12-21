/*
 * QuickJS Intl context value slots
 */

#ifndef QUICKJS_INTL_H
#define QUICKJS_INTL_H

/* indices of the per-context values used by the Intl and Temporal builtins */
enum {
    JS_INTL_CTOR_NUMBERFORMAT = 0,
    JS_INTL_CTOR_DATETIMEFORMAT,
    JS_INTL_CTOR_COLLATOR,
    JS_INTL_CTOR_LISTFORMAT,
    JS_INTL_CTOR_LOCALE,
    JS_INTL_CTOR_DURATIONFORMAT,
    JS_INTL_FALLBACK_SYMBOL,
    JS_CONTEXT_VALUE_COUNT,
};

#endif /* QUICKJS_INTL_H */
