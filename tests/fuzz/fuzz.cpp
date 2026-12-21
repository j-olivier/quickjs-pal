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
#define JS_HOST_BUILD
#include "internal.h"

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
    rt->SetMemoryLimit(256 << 20);
    rt->SetMaxStackSize(512 << 10);
    rt->SetInterruptHandler(interrupt_cb, NULL);
    JSContext *ctx = rt->NewContext();
    if (!ctx)
        abort();
    return ctx;
}

static void free_ctx(JSContext *ctx)
{
    JSRuntime *rt = ctx->GetRuntime();
    JS_FreeContext(ctx);
    rt->FreeRuntime();
}

/* the source must be NUL terminated */
static char *dup0(const uint8_t *data, size_t size)
{
    char *s = (char *)malloc(size + 1);
    memcpy(s, data, size);
    s[size] = 0;
    return s;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    JSContext *ctx = new_ctx();
    JSValue v;

#if defined(FUZZ_TARGET_eval)
    char *src = dup0(data, size);
    int flags = JS_EVAL_FLAG_COMPILE_ONLY;
    if (size && (data[0] & 1))
        flags |= JS_EVAL_TYPE_MODULE;
    v = ctx->Eval(src, size, "<fuzz>", flags);
    ctx->FreeValue(v);
    free(src);
#elif defined(FUZZ_TARGET_bytecode)
    v = ctx->ReadObject(data, size, JS_READ_OBJ_BYTECODE);
    ctx->FreeValue(v);
#elif defined(FUZZ_TARGET_regexp)
    const uint8_t *p = (const uint8_t *)memchr(data, '\n', size);
    size_t flen = p ? (size_t)(p - data) : size;
    char *flags = dup0(data, flen);
    const uint8_t *pat = data + flen + (p ? 1 : 0);
    size_t rest = size - flen - (p ? 1 : 0);
    const uint8_t *q = (const uint8_t *)memchr(pat, '\n', rest);
    size_t plen = q ? (size_t)(q - pat) : rest;
    const uint8_t *subj = pat + plen + (q ? 1 : 0);
    size_t slen = rest - plen - (q ? 1 : 0);
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue ctor = ctx->GetPropertyStr(global, CSTR("RegExp"));
    JSValue args[2] = { ctx->NewStringLen((const char *)pat, plen),
                        ctx->NewStringLen(flags, flen) };
    JSValue re = ctx->CallConstructor(ctor, 2, args);
    if (!JS_IsException(re)) {
        JSValue exec = ctx->GetPropertyStr(re, CSTR("exec"));
        JSValue arg = ctx->NewStringLen((const char *)subj, slen);
        v = ctx->Call(exec, re, 1, &arg);
        ctx->FreeValue(v);
        ctx->FreeValue(arg);
        ctx->FreeValue(exec);
    }
    ctx->FreeValue(re);
    ctx->FreeValue(args[0]);
    ctx->FreeValue(args[1]);
    ctx->FreeValue(ctor);
    ctx->FreeValue(global);
    free(flags);
#elif defined(FUZZ_TARGET_json)
    char *src = dup0(data, size);
    v = ctx->ParseJSON(src, size, "<fuzz>");
    ctx->FreeValue(v);
    free(src);
#else
#error "define FUZZ_TARGET_<eval|bytecode|regexp|json>"
#endif
    free_ctx(ctx);
    return 0;
}
