/* libFuzzer harnesses for the engine; the target is picked with
   -DFUZZ_TARGET_<eval|bytecode|regexp|json> (see build.sh).

   eval      parse + compile (+ the type pass) of arbitrary source text,
             never executed
   bytecode  JS_ReadObject() on arbitrary bytes, i.e. the loader of
             serialized bytecode
   regexp    RegExp compile + exec: input = flags (first line) / pattern
             (second line) / subject (rest)
   json      JSON.parse of arbitrary text */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"

/* bound the run time of an input (loops, regexp backtracking) */
static int poll_count;

static int interrupt_cb(JSRuntime *rt, void *opaque)
{
    return ++poll_count > 20000;
}

static JSContext *new_ctx(void)
{
    JSRuntime *rt = JS_NewRuntime();
    poll_count = 0;
    if (!rt)
        abort();
    JS_SetMemoryLimit(rt, 256 << 20);
    JS_SetMaxStackSize(rt, 512 << 10);
    JS_SetInterruptHandler(rt, interrupt_cb, NULL);
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx)
        abort();
    return ctx;
}

static void free_ctx(JSContext *ctx)
{
    JSRuntime *rt = JS_GetRuntime(ctx);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

/* the source must be NUL terminated */
static char *dup0(const uint8_t *data, size_t size)
{
    char *s = malloc(size + 1);
    memcpy(s, data, size);
    s[size] = 0;
    return s;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    JSContext *ctx = new_ctx();
    JSValue v;

#if defined(FUZZ_TARGET_eval)
    char *src = dup0(data, size);
    int flags = JS_EVAL_FLAG_COMPILE_ONLY;
    if (size && (data[0] & 1))
        flags |= JS_EVAL_TYPE_MODULE;
    v = JS_Eval(ctx, src, size, "<fuzz>", flags);
    JS_FreeValue(ctx, v);
    free(src);
#elif defined(FUZZ_TARGET_bytecode)
    v = JS_ReadObject(ctx, data, size, JS_READ_OBJ_BYTECODE);
    JS_FreeValue(ctx, v);
#elif defined(FUZZ_TARGET_regexp)
    const uint8_t *p = memchr(data, '\n', size);
    size_t flen = p ? (size_t)(p - data) : size;
    char *flags = dup0(data, flen);
    const uint8_t *pat = data + flen + (p ? 1 : 0);
    size_t rest = size - flen - (p ? 1 : 0);
    const uint8_t *q = memchr(pat, '\n', rest);
    size_t plen = q ? (size_t)(q - pat) : rest;
    const uint8_t *subj = pat + plen + (q ? 1 : 0);
    size_t slen = rest - plen - (q ? 1 : 0);
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue ctor = JS_GetPropertyStr(ctx, global, "RegExp");
    JSValue args[2] = { JS_NewStringLen(ctx, (const char *)pat, plen),
                        JS_NewString(ctx, flags) };
    JSValue re = JS_CallConstructor(ctx, ctor, 2, args);
    if (!JS_IsException(re)) {
        JSValue exec = JS_GetPropertyStr(ctx, re, "exec");
        JSValue arg = JS_NewStringLen(ctx, (const char *)subj, slen);
        v = JS_Call(ctx, exec, re, 1, &arg);
        JS_FreeValue(ctx, v);
        JS_FreeValue(ctx, arg);
        JS_FreeValue(ctx, exec);
    }
    JS_FreeValue(ctx, re);
    JS_FreeValue(ctx, args[0]);
    JS_FreeValue(ctx, args[1]);
    JS_FreeValue(ctx, ctor);
    JS_FreeValue(ctx, global);
    free(flags);
#elif defined(FUZZ_TARGET_json)
    char *src = dup0(data, size);
    v = JS_ParseJSON(ctx, src, size, "<fuzz>");
    JS_FreeValue(ctx, v);
    free(src);
#else
#error "define FUZZ_TARGET_<eval|bytecode|regexp|json>"
#endif
    free_ctx(ctx);
    return 0;
}
