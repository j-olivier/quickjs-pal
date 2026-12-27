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
static int pollCount;

static int interruptCallback(JSRuntime *runtime, void *opaque)
{
    return ++pollCount > 3000;
}

static JSContext *newContext(void)
{
    JSRuntime *runtime = JS_NewRuntime();
    pollCount = 0;
    if (!runtime)
        abort();
    runtime->SetMemoryLimit(256 << 20);
    runtime->SetMaxStackSize(512 << 10);
    runtime->SetInterruptHandler(interruptCallback, NULL);
    JSContext *context = runtime->NewContext();
    if (!context)
        abort();
    return context;
}

static void freeContext(JSContext *context)
{
    JSRuntime *runtime = context->GetRuntime();
    JS_FreeContext(context);
    runtime->FreeRuntime();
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
    JSContext *context = newContext();
    JSValue v;

#if defined(FUZZ_TARGET_eval)
    char *source = dup0(data, size);
    int flags = JS_EVAL_FLAG_COMPILE_ONLY;
    if (size && (data[0] & 1))
        flags |= JS_EVAL_TYPE_MODULE;
    v = context->Eval(source, size, "<fuzz>", flags);
    context->FreeValue(v);
    free(source);
#elif defined(FUZZ_TARGET_bytecode)
    v = context->ReadObject(data, size, JS_READ_OBJ_BYTECODE);
    context->FreeValue(v);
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
    JSValue global = JS_GetGlobalObject(context);
    JSValue constructor = context->GetPropertyStr(global, CSTR("RegExp"));
    JSValue arguments[2] = { context->NewStringLen((const char *)pat, plen),
                        context->NewStringLen(flags, flen) };
    JSValue re = context->CallConstructor(constructor, 2, arguments);
    if (!JS_IsException(re)) {
        JSValue exec = context->GetPropertyStr(re, CSTR("exec"));
        JSValue argument = context->NewStringLen((const char *)subj, slen);
        v = context->Call(exec, re, 1, &argument);
        context->FreeValue(v);
        context->FreeValue(argument);
        context->FreeValue(exec);
    }
    context->FreeValue(re);
    context->FreeValue(arguments[0]);
    context->FreeValue(arguments[1]);
    context->FreeValue(constructor);
    context->FreeValue(global);
    free(flags);
#elif defined(FUZZ_TARGET_json)
    char *source = dup0(data, size);
    v = context->ParseJSON(source, size, "<fuzz>");
    context->FreeValue(v);
    free(source);
#else
#error "define FUZZ_TARGET_<eval|bytecode|regexp|json>"
#endif
    freeContext(context);
    return 0;
}
