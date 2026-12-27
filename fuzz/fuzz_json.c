// Copyright 2025 Google LLC
// Fuzz target for QuickJS JSON operations

#include "quickjs.h"
#include "libc/libc.h"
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
    
    char parseScript[8192];
    snprintf(parseScript, sizeof(parseScript), 
             "JSON.parse(JSON.stringify(%s))", input);
    
    JSValue parseResult = JS_Eval(context, parseScript, strlen(parseScript), 
                                    "<json-fuzz>", 0);
    
    if (JS_IsException(parseResult)) {
        JS_GetException(context);
    } else {
        JS_FreeValue(context, parseResult);
    }
    
    char directParse[16384];
    snprintf(directParse, sizeof(directParse), "JSON.parse('");
    
    size_t scriptLength = strlen(directParse);
    for (size_t i = 0; i < size && scriptLength < sizeof(directParse) - 20; i++) {
        char c = input[i];
        if (c == '\\' || c == '\'') {
            directParse[scriptLength++] = '\\';
        }
        if (c >= 32 && c < 127) {
            directParse[scriptLength++] = c;
        }
    }
    strcat(directParse + scriptLength, "');");
    
    JSValue directResult = JS_Eval(context, directParse, strlen(directParse), 
                                     "<json-direct>", 0);
    if (JS_IsException(directResult)) {
        JS_GetException(context);
    } else {
        JS_FreeValue(context, directResult);
    }
    
    char stringifyScript[8192];
    snprintf(stringifyScript, sizeof(stringifyScript),
             "var obj = { data: %s, num: 123, str: 'test', bool: true, nullv: null, "
             "arr: [1,2,3], nested: { a: 1 } }; JSON.stringify(obj);",
             input);
    
    JSValue stringifyResult = JS_Eval(context, stringifyScript, 
                                        strlen(stringifyScript), "<json-stringify>", 0);
    if (JS_IsException(stringifyResult)) {
        JS_GetException(context);
    } else {
        const char* str = JS_ToCString(context, stringifyResult);
        if (str) {
            JS_FreeCString(context, str);
        }
        JS_FreeValue(context, stringifyResult);
    }
    
    const char* spacingTests[] = {
        "JSON.stringify({a:1,b:2})",
        "JSON.stringify({a:1,b:2}, null, 2)",
        "JSON.stringify({a:1,b:2}, null, '  ')",
        "JSON.stringify([1,2,3])",
        "JSON.stringify(null)",
        "JSON.stringify(undefined)",
        "JSON.stringify(123)",
        "JSON.stringify('string')",
        "JSON.stringify(true)",
    };
    
    for (size_t i = 0; i < sizeof(spacingTests) / sizeof(spacingTests[0]); i++) {
        JSValue r = JS_Eval(context, spacingTests[i], strlen(spacingTests[i]), 
                            "<json-test>", 0);
        if (!JS_IsException(r)) {
            JS_FreeValue(context, r);
        } else {
            JS_GetException(context);
        }
    }
    
    const char* reviverTest = "JSON.parse('{\"a\":1,\"b\":2}', function(k,v) { return v; })";
    JSValue reviverResult = JS_Eval(context, reviverTest, strlen(reviverTest), 
                                       "<json-reviver>", 0);
    if (!JS_IsException(reviverResult)) {
        JS_FreeValue(context, reviverResult);
    } else {
        JS_GetException(context);
    }
    
    const char* replacerTest = "JSON.stringify({a:1,b:2}, function(k,v) { return v; })";
    JSValue replacerResult = JS_Eval(context, replacerTest, strlen(replacerTest),
                                       "<json-replacer>", 0);
    if (!JS_IsException(replacerResult)) {
        JS_FreeValue(context, replacerResult);
    } else {
        JS_GetException(context);
    }
    
    free(input);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    
    return 0;
}
