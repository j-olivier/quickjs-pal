// Copyright 2025 Google LLC
// Fuzz target for QuickJS ES6 module parsing

#include "quickjs.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 1) return 0;
    
    JSRuntime* runtime = JS_NewRuntime();
    if (!runtime) return 0;
    
    JSContext* context = JS_NewContext(runtime);
    if (!context) {
        JS_FreeRuntime(runtime);
        return 0;
    }
    
    char* input = malloc(size + 1);
    if (!input) {
        JS_FreeContext(context);
        JS_FreeRuntime(runtime);
        return 0;
    }
    memcpy(input, data, size);
    input[size] = '\0';
    
    const char* exportPatterns[] = {
        "export default %s;",
        "export const x = %s;",
        "export let x = %s;",
        "export var x = %s;",
        "export function f() { %s }",
        "export class C { %s }",
        "export { %s };",
        "export * from '%s';",
        "export { %s } from 'module';",
        "export { default as x } from '%s';",
    };
    
    int patternIndex = data[0] % (sizeof(exportPatterns) / sizeof(exportPatterns[0]));
    
    char script[8192];
    snprintf(script, sizeof(script), exportPatterns[patternIndex], input);
    
    JSValue result = JS_Eval(context, script, strlen(script), "<input>",
                               JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    
    if (!JS_IsException(result)) {
        JS_FreeValue(context, result);
    } else {
        JS_GetException(context);
    }
    
    JSValue result2 = JS_Eval(context, input, size, "<input>", JS_EVAL_FLAG_COMPILE_ONLY);
    if (!JS_IsException(result2)) {
        JS_FreeValue(context, result2);
    } else {
        JS_GetException(context);
    }
    
    const char* importPatterns[] = {
        "import '%s';",
        "import x from '%s';",
        "import * as x from '%s';",
        "import { x } from '%s';",
        "import { x as y } from '%s';",
        "import x, { y } from '%s';",
        "import x, * as y from '%s';",
    };
    
    int importIndex = (data[0] >> 4) % (sizeof(importPatterns) / sizeof(importPatterns[0]));
    char importScript[8192];
    char* sanitized = malloc(size + 1);
    if (sanitized) {
        size_t j = 0;
        for (size_t i = 0; i < size && j < size; i++) {
            if (data[i] != '\'' && data[i] != '"' && data[i] != '\n' && data[i] != '\r') {
                sanitized[j++] = data[i];
            }
        }
        sanitized[j] = '\0';
        
        snprintf(importScript, sizeof(importScript), importPatterns[importIndex], sanitized);
        
        JSValue importResult = JS_Eval(context, importScript, strlen(importScript), "<input>",
                                         JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        if (!JS_IsException(importResult)) {
            JS_FreeValue(context, importResult);
        } else {
            JS_GetException(context);
        }
        
        free(sanitized);
    }
    
    free(input);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    
    return 0;
}
