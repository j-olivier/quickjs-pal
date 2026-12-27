/* Copyright 2020 Google Inc.

 Licensed under the Apache License, Version 2.0 (the "License");
 you may not use this file except in compliance with the License.
 You may obtain a copy of the License at

 http://www.apache.org/licenses/LICENSE-2.0

 Unless required by applicable law or agreed to in writing, software
 distributed under the License is distributed on an "AS IS" BASIS,
 WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 See the License for the specific language governing permissions and
 limitations under the License.
 */

#include "quickjs.h"
#include "libc/libc.h"
#include "util/cutils.h"
#include "fuzz/fuzz_common.h"

#include <stdint.h>
#include <stdio.h>


int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size == 0)
        return 0;

    JSRuntime *runtime = JS_NewRuntime();
    JSContext *context = JS_NewContext(runtime);
    testOneInputInitialize(runtime, context);

    uint8_t *nullTerminatedData = malloc(size + 1);
    memcpy(nullTerminatedData, data, size);
    nullTerminatedData[size] = 0;

    JSValue object = JS_Eval(context, (const char *)nullTerminatedData, size, "<none>", JS_EVAL_FLAG_COMPILE_ONLY | JS_EVAL_TYPE_MODULE);
    free(nullTerminatedData);
    //TODO target with JS_ParseJSON
    if (JS_IsException(object)) {
        jsStdFreeHandlers(runtime);
        JS_FreeValue(context, object);
        JS_FreeContext(context);
        JS_FreeRuntime(runtime);
        return 0;
    }
    object = jsStdAwait(context, object);
    size_t bytecodeSize;
    uint8_t* bytecode = JS_WriteObject(context, &bytecodeSize, object, JS_WRITE_OBJ_BYTECODE);
    JS_FreeValue(context, object);
    if (!bytecode) {
        jsStdFreeHandlers(runtime);
        JS_FreeContext(context);
        JS_FreeRuntime(runtime);
        return 0;
    }
    object = JS_ReadObject(context, bytecode, bytecodeSize, JS_READ_OBJ_BYTECODE);
    jsFree(context, bytecode);
    if (JS_IsException(object)) {
        jsStdFreeHandlers(runtime);
        JS_FreeContext(context);
        JS_FreeRuntime(runtime);
        return 0;
    }
    resetNbinterrupts();
    /* this is based on
     * js_std_eval_binary(ctx, bytecode, bytecode_size, 0);
     * modified so as not to exit on JS exception
     */
    JSValue value;
    if (JS_VALUE_GET_TAG(object) == JS_TAG_MODULE) {
        if (JS_ResolveModule(context, object) < 0) {
            JS_FreeValue(context, object);
            jsStdFreeHandlers(runtime);
            JS_FreeContext(context);
            JS_FreeRuntime(runtime);
            return 0;
        }
        jsModuleSetImportMeta(context, object, FALSE, TRUE);
    }
    value = JS_EvalFunction(context, object);
    if (JS_IsException(value)) {
        jsStdDumpError(context);
    } else {
        jsStdLoop(context);
    }
    JS_FreeValue(context, value);
    jsStdFreeHandlers(runtime);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);

    return 0;
}
