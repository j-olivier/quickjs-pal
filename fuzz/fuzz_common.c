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

#include <string.h>

#include "fuzz/fuzz_common.h"

// handle timeouts from infinite loops
static int interruptHandler(JSRuntime *runtime, void *opaque)
{
    nbinterrupts++;
    return (nbinterrupts > 100);
}

void resetNbinterrupts() {
    nbinterrupts = 0;
}

void testOneInputInitialize(JSRuntime *runtime, JSContext *context) {
    // 64 Mo
    JS_SetMemoryLimit(runtime, 0x4000000);
    // 64 Kb
    JS_SetMaxStackSize(runtime, 0x10000);

    JS_SetModuleLoaderFunc(runtime, NULL, jsModuleLoader, NULL);
    JS_SetInterruptHandler(JS_GetRuntime(context), interruptHandler, NULL);
    jsStdAddHelpers(context, 0, NULL);

    // Load os and std
    jsStdInitializeHandlers(runtime);
    jsInitializeModuleStd(context, "std");
    jsInitializeModuleOs(context, "os");
    const char *str = "import * as std from 'std';\n"
                "import * as os from 'os';\n"
                "globalThis.std = std;\n"
                "globalThis.os = os;\n";
    JSValue stdValue = JS_Eval(context, str, strlen(str), "<input>", JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    if (!JS_IsException(stdValue)) {
        jsModuleSetImportMeta(context, stdValue, 1, 1);
        stdValue = JS_EvalFunction(context, stdValue);
    } else {
        jsStdDumpError(context);
    }
    stdValue = jsStdAwait(context, stdValue);
    JS_FreeValue(context, stdValue);
}
