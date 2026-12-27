// Copyright 2025 Google LLC
// Fuzz target for QuickJS RegExp compilation

#include "quickjs.h"
#include "libc/libc.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 2) return 0;
    
    JSRuntime* runtime = JS_NewRuntime();
    if (!runtime) return 0;
    
    JSContext* context = JS_NewContext(runtime);
    if (!context) {
        JS_FreeRuntime(runtime);
        return 0;
    }
    
    size_t patternLength = size / 2;
    size_t flagsLength = size - patternLength;
    
    if (patternLength == 0 || flagsLength == 0) {
        JS_FreeContext(context);
        JS_FreeRuntime(runtime);
        return 0;
    }
    
    char* pattern = malloc(patternLength + 1);
    char* flags = malloc(flagsLength + 1);
    
    if (!pattern || !flags) {
        free(pattern);
        free(flags);
        JS_FreeContext(context);
        JS_FreeRuntime(runtime);
        return 0;
    }
    
    memcpy(pattern, data, patternLength);
    pattern[patternLength] = '\0';
    
    memcpy(flags, data + patternLength, flagsLength);
    flags[flagsLength] = '\0';
    
    char validFlags[16];
    size_t validIndex = 0;
    const char* valid = "gimsuy";
    for (size_t i = 0; i < flagsLength && validIndex < sizeof(validFlags) - 1; i++) {
        if (strchr(valid, flags[i]) && !strchr(validFlags, flags[i])) {
            validFlags[validIndex++] = flags[i];
        }
    }
    validFlags[validIndex] = '\0';
    
    char script[8192];
    char escapedPattern[4096];
    size_t escIndex = 0;
    for (size_t i = 0; i < patternLength && escIndex < sizeof(escapedPattern) - 2; i++) {
        if (pattern[i] == '\\' || pattern[i] == '"' || pattern[i] == '\n' || 
            pattern[i] == '\r' || pattern[i] == '\t') {
            escapedPattern[escIndex++] = '\\';
        }
        escapedPattern[escIndex++] = pattern[i];
    }
    escapedPattern[escIndex] = '\0';
    
    snprintf(script, sizeof(script), "new RegExp(\"%s\", \"%s\")", 
             escapedPattern, validFlags);
    
    JSValue regexpResult = JS_Eval(context, script, strlen(script), "<regexp>", 0);
    
    if (!JS_IsException(regexpResult)) {
        const char* testStrings[] = {
            "'test string'",
            "''",
            "'aaaaaaaaaa'",
            "'1234567890'",
            "'!@#$%^&*()'",
        };
        
        for (size_t i = 0; i < sizeof(testStrings) / sizeof(testStrings[0]); i++) {
            char matchScript[4096];
            snprintf(matchScript, sizeof(matchScript),
                     "var re = %s; re.test(%s); re.exec(%s); %s.match(re);",
                     script, testStrings[i], testStrings[i], testStrings[i]);
            
            JSValue matchResult = JS_Eval(context, matchScript, strlen(matchScript), 
                                           "<regexp-match>", 0);
            if (!JS_IsException(matchResult)) {
                JS_FreeValue(context, matchResult);
            } else {
                JS_GetException(context);
            }
        }
        
        const char* splitTest = "'a,b,c,d'.split(/,/)";
        JSValue splitResult = JS_Eval(context, splitTest, strlen(splitTest), 
                                       "<regexp-split>", 0);
        if (!JS_IsException(splitResult)) {
            JS_FreeValue(context, splitResult);
        } else {
            JS_GetException(context);
        }
        
        const char* replaceTest = "'hello world'.replace(/world/, 'universe')";
        JSValue replaceResult = JS_Eval(context, replaceTest, strlen(replaceTest),
                                          "<regexp-replace>", 0);
        if (!JS_IsException(replaceResult)) {
            JS_FreeValue(context, replaceResult);
        } else {
            JS_GetException(context);
        }
        
        const char* searchTest = "'abc123def'.search(/[0-9]+/)";
        JSValue searchResult = JS_Eval(context, searchTest, strlen(searchTest),
                                         "<regexp-search>", 0);
        if (!JS_IsException(searchResult)) {
            JS_FreeValue(context, searchResult);
        } else {
            JS_GetException(context);
        }
        
        JS_FreeValue(context, regexpResult);
    } else {
        JS_GetException(context);
    }
    
    char literalScript[4096];
    char slashEscaped[2048];
    size_t slashIndex = 0;
    for (size_t i = 0; i < patternLength && slashIndex < sizeof(slashEscaped) - 2; i++) {
        if (pattern[i] == '/') {
            slashEscaped[slashIndex++] = '\\';
        }
        slashEscaped[slashIndex++] = pattern[i];
    }
    slashEscaped[slashIndex] = '\0';
    
    snprintf(literalScript, sizeof(literalScript), "/%s/%s.test('test')", slashEscaped, validFlags);
    
    JSValue literalResult = JS_Eval(context, literalScript, strlen(literalScript),
                                      "<regexp-literal>", 0);
    if (!JS_IsException(literalResult)) {
        JS_FreeValue(context, literalResult);
    } else {
        JS_GetException(context);
    }
    
    const char* builtinTests[] = {
        "RegExp.prototype.compile",
        "/a/g[Symbol.match]('a')",
        "/a/g[Symbol.replace]('a', 'b')",
        "/a/g[Symbol.search]('a')",
        "/a/g[Symbol.split]('a,b,a')",
    };
    
    for (size_t i = 0; i < sizeof(builtinTests) / sizeof(builtinTests[0]); i++) {
        JSValue r = JS_Eval(context, builtinTests[i], strlen(builtinTests[i]),
                            "<regexp-builtin>", 0);
        if (!JS_IsException(r)) {
            JS_FreeValue(context, r);
        } else {
            JS_GetException(context);
        }
    }
    
    free(pattern);
    free(flags);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    
    return 0;
}
