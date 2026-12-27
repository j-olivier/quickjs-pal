/*
 * QuickJS C library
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
#ifndef QUICKJS_LIBC_H
#define QUICKJS_LIBC_H

#include <stdio.h>
#include <stdlib.h>

#include "quickjs.h"

#ifdef __cplusplus
extern "C" {
#endif

JSModuleDef *jsInitializeModuleStd(JSContext *context, const char *module_name);
JSModuleDef *jsInitializeModuleOs(JSContext *context, const char *module_name);
void jsStdAddHelpers(JSContext *context, int argumentCount, char **argumentValues);
void jsStdLoop(JSContext *context);
JSValue jsStdAwait(JSContext *context, JSValue object);
void jsStdInitializeHandlers(JSRuntime *runtime);
void jsStdFreeHandlers(JSRuntime *runtime);
void jsStdDumpError(JSContext *context);
uint8_t *jsLoadFile(JSContext *context, size_t *pbufLength, const char *filename);
int jsModuleSetImportMeta(JSContext *context, JSValueConst functionValue,
                              JS_BOOL useRealpath, JS_BOOL isMain);
enum {
    JS_IMPORT_TYPE_JS,
    JS_IMPORT_TYPE_JSON,
    JS_IMPORT_TYPE_JSON5,
    JS_IMPORT_TYPE_TEXT,
    JS_IMPORT_TYPE_BYTES,
};
int jsModuleImportType(JSContext *context, JSValueConst attributes);

int jsModuleCheckAttributes(JSContext *context, void *opaque, JSValueConst attributes);
JSModuleDef *jsModuleLoader(JSContext *context,
                              const char *module_name, void *opaque,
                              JSValueConst attributes);
void jsStdEvalBinary(JSContext *context, const uint8_t *buffer, size_t bufferLength,
                        int flags);
void jsStdEvalBinaryDataModule(JSContext *context,
                                    const uint8_t *buffer, size_t bufferLength,
                                    const char *module_name);
void jsStdPromiseRejectionTracker(JSContext *context, JSValueConst promise,
                                      JSValueConst reason,
                                      JS_BOOL isHandled, void *opaque);
void jsStdSetWorkerNewContextFunction(JSContext *(*func)(JSRuntime *runtime));

#ifdef __cplusplus
} /* extern "C" { */
#endif

#endif /* QUICKJS_LIBC_H */
