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
#include "fuzz/fuzz_common.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size == 0)
        return 0;

    JSRuntime *runtime = JS_NewRuntime();
    JSContext *context = JS_NewContext(runtime);
    testOneInputInitialize(runtime, context);

    uint8_t *nullTerminatedData = malloc(size + 1);
    memcpy(nullTerminatedData, data, size);
    nullTerminatedData[size] = 0;

    resetNbinterrupts();
    //the final 0 does not count (as in strlen)
    JSValue value = JS_Eval(context, (const char *)nullTerminatedData, size, "<none>", JS_EVAL_TYPE_GLOBAL);
    free(nullTerminatedData);
    //TODO targets with JS_ParseJSON, JS_ReadObject
    if (!JS_IsException(value)) {
        jsStdLoop(context);
        JS_FreeValue(context, value);
    }
    jsStdFreeHandlers(runtime);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    return 0;
}
