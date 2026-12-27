// Copyright 2025 Google LLC
// Fuzz target for QuickJS bytecode execution

#include "quickjs.h"
#include "libc/libc.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 8) return 0; // Need at least minimal bytecode header
    
    JSRuntime* runtime = JS_NewRuntime();
    if (!runtime) return 0;
    
    JSContext* context = JS_NewContext(runtime);
    if (!context) {
        JS_FreeRuntime(runtime);
        return 0;
    }
    
    char loadScript[256];
    snprintf(loadScript, sizeof(loadScript),
             "(function() { "
             "  var buf = new Uint8Array(%zu); "
             "  for (var i = 0; i < %zu; i++) buf[i] = 0; "
             "  return evalBinary(buf); "
             "})()", size, size);
    
    JSValue evalResult = JS_Eval(context, loadScript, strlen(loadScript), 
                                   "<bytecode-load>", 0);
    
    if (!JS_IsException(evalResult)) {
        JS_FreeValue(context, evalResult);
    } else {
        JS_GetException(context);
    }
    
    const char* simpleScript = "({ a: 1, b: 'test', c: function() { return 42; } })";
    
    JSValue bytecode = JS_Eval(context, simpleScript, strlen(simpleScript),
                                "<compile>", JS_EVAL_FLAG_COMPILE_ONLY);
    
    if (!JS_IsException(bytecode)) {
        size_t bytecodeLength;
        uint8_t* bytecodeBuffer = JS_WriteObject(context, &bytecodeLength, bytecode, 
                                                JS_WRITE_OBJ_BYTECODE);
        
        if (bytecodeBuffer) {
            JSValue loaded = JS_ReadObject(context, bytecodeBuffer, bytecodeLength,
                                            JS_READ_OBJ_BYTECODE);
            
            if (!JS_IsException(loaded)) {
                JSValue result = JS_EvalFunction(context, loaded);
                if (!JS_IsException(result)) {
                    JS_FreeValue(context, result);
                } else {
                    JS_GetException(context);
                }
            } else {
                JS_GetException(context);
            }
            
            jsFree(context, bytecodeBuffer);
        }
        
        JS_FreeValue(context, bytecode);
    } else {
        JS_GetException(context);
    }
    
    if (size >= 8) {
        uint8_t* fakeBytecode = malloc(size);
        if (fakeBytecode) {
            memcpy(fakeBytecode, data, size);
            
            if (data[0] % 2 == 0) {
                fakeBytecode[0] = 'Q';
                fakeBytecode[1] = 'C';
                fakeBytecode[2] = 'A';
                fakeBytecode[3] = 'M';
            }
            
            JSValue malformed = JS_ReadObject(context, fakeBytecode, size,
                                               JS_READ_OBJ_BYTECODE);
            if (!JS_IsException(malformed)) {
                JS_FreeValue(context, malformed);
            } else {
                JS_GetException(context);
            }
            
            free(fakeBytecode);
        }
    }
    
    const char* evalScriptTest = "typeof std !== 'undefined' ? std.evalScript : null";
    JSValue stdCheck = JS_Eval(context, evalScriptTest, strlen(evalScriptTest),
                                 "<std-check>", 0);
    if (!JS_IsException(stdCheck)) {
        JS_FreeValue(context, stdCheck);
    } else {
        JS_GetException(context);
    }
    
    const char* moduleScript = "export default 42; export const x = 123;";
    JSValue moduleBytecode = JS_Eval(context, moduleScript, strlen(moduleScript),
                                       "<module-compile>", 
                                       JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    
    if (!JS_IsException(moduleBytecode)) {
        size_t modByteCodeLength;
        uint8_t* modByteCodeBuffer = JS_WriteObject(context, &modByteCodeLength, moduleBytecode,
                                              JS_WRITE_OBJ_BYTECODE);
        
        if (modByteCodeBuffer) {
            JSValue modLoaded = JS_ReadObject(context, modByteCodeBuffer, modByteCodeLength,
                                                JS_READ_OBJ_BYTECODE);
            if (!JS_IsException(modLoaded)) {
                JSValue modResult = JS_EvalFunction(context, modLoaded);
                if (!JS_IsException(modResult)) {
                    JS_FreeValue(context, modResult);
                } else {
                    JS_GetException(context);
                }
            } else {
                JS_GetException(context);
            }
            
            jsFree(context, modByteCodeBuffer);
        }
        
        JS_FreeValue(context, moduleBytecode);
    } else {
        JS_GetException(context);
    }
    
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    
    return 0;
}
