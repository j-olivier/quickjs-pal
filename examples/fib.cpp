/*
 * QuickJS: Example of C module
 *
 * Copyright (c) 2017-2018 Fabrice Bellard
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
#include "quickjs.h"
#define JS_HOST_BUILD
#include "internal.h"

#define countof(x) (sizeof(x) / sizeof((x)[0]))

static int fib(int n)
{
    if (n <= 0)
        return 0;
    else if (n == 1)
        return 1;
    else
        return fib(n - 1) + fib(n - 2);
}

static JSValue jsFib(JSContext *context, JSValueConst thisValue,
                      int argumentCount, JSValueConst *argumentValues)
{
    int n, result;
    if (context->ToInt32(&n, argumentValues[0]))
        return JS_EXCEPTION;
    result = fib(n);
    return context->NewInt32(result);
}

static const JSCFunctionListEntry jsFibFunctions[] = {
    JS_CFUNC_DEF("fib", 1, jsFib ),
};

static int jsFibInitialize(JSContext *context, JSModuleDef *m)
{
    return context->SetModuleExportList(m, jsFibFunctions,
                                  countof(jsFibFunctions));
}

#ifdef JS_SHARED_LIBRARY
#define JS_INIT_MODULE jsInitializeModule
#else
#define JS_INIT_MODULE jsInitializeModuleFib
#endif

extern "C" JSModuleDef *JS_INIT_MODULE(JSContext *context, const char *module_name)
{
    JSModuleDef *m;
    m = context->NewCModule(CString::FromNul(module_name, CSTRING_MAX_LEN), jsFibInitialize);
    if (!m)
        return NULL;
    context->AddModuleExportList(m, jsFibFunctions, countof(jsFibFunctions));
    return m;
}
