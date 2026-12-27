/*
 * QuickJS: binary JSON module (test only)
 *
 * Copyright (c) 2017-2019 Fabrice Bellard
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
#include "libc/libc.h"
#include "util/cutils.h"
#define JS_HOST_BUILD
#include "internal.h"

static JSValue jsBjsonRead(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    uint8_t *buffer;
    uint64_t position, length;
    JSValue object;
    size_t size;
    int flags;

    if (context->ToIndex(&position, argumentValues[1]))
        return JS_EXCEPTION;
    if (context->ToIndex(&length, argumentValues[2]))
        return JS_EXCEPTION;
    buffer = context->GetArrayBuffer(&size, argumentValues[0]);
    if (!buffer)
        return JS_EXCEPTION;
    if (position + length > size)
        return JS_ThrowRangeError(context, "array buffer overflow");
    flags = 0;
    if (context->ToBool(argumentValues[3]))
        flags |= JS_READ_OBJ_REFERENCE;
    object = context->ReadObject(buffer + position, length, flags);
    return object;
}

static JSValue jsBjsonWrite(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues)
{
    size_t length;
    uint8_t *buffer;
    JSValue array;
    int flags;

    flags = 0;
    if (context->ToBool(argumentValues[1]))
        flags |= JS_WRITE_OBJ_REFERENCE;
    buffer = context->WriteObject(&length, argumentValues[0], flags);
    if (!buffer)
        return JS_EXCEPTION;
    array = context->NewArrayBufferCopy(buffer, length);
    jsFree(context, buffer);
    return array;
}

static const JSCFunctionListEntry jsBjsonFunctions[] = {
    JS_CFUNC_DEF("read", 4, jsBjsonRead ),
    JS_CFUNC_DEF("write", 2, jsBjsonWrite ),
};

static int jsBjsonInitialize(JSContext *context, JSModuleDef *m)
{
    return context->SetModuleExportList(m, jsBjsonFunctions,
                                  countof(jsBjsonFunctions));
}

#ifdef JS_SHARED_LIBRARY
#define JS_INIT_MODULE jsInitializeModule
#else
#define JS_INIT_MODULE jsInitializeModuleBjson
#endif

extern "C" JSModuleDef *JS_INIT_MODULE(JSContext *context, const char *module_name)
{
    JSModuleDef *m;
    m = context->NewCModule(CString::FromNul(module_name, CSTRING_MAX_LEN), jsBjsonInitialize);
    if (!m)
        return NULL;
    context->AddModuleExportList(m, jsBjsonFunctions, countof(jsBjsonFunctions));
    return m;
}
