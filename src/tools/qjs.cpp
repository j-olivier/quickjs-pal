/*
 * QuickJS stand alone interpreter
 *
 * Copyright (c) 2017-2021 Fabrice Bellard
 * Copyright (c) 2017-2021 Charlie Gordon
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
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>
#include <inttypes.h>
#include <string.h>
#include <assert.h>
#if !defined(_MSC_VER)
#include <unistd.h>
#endif
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#if defined(__APPLE__)
#include <malloc/malloc.h>
#elif defined(__linux__) || defined(__GLIBC__)
#include <malloc.h>
#elif defined(__FreeBSD__)
#include <malloc_np.h>
#endif

#include "util/cutils.h"
#include "libc/libc.h"
#define JS_HOST_BUILD
#include "internal.h"

#ifdef __cplusplus
extern "C" {
#endif
extern const uint8_t qjsc_repl[];
extern const uint32_t qjsc_repl_size;
#ifdef __cplusplus
}
#endif

#ifdef CONFIG_TEMPORAL_INTL
static int enableExperimental = 0;
#endif

static int evalBuffer(JSContext *context, const void *buffer, int bufferLength,
                    const char *filename, int evalFlags)
{
    JSValue value;
    int returnValue;

    if ((evalFlags & JS_EVAL_TYPE_MASK) == JS_EVAL_TYPE_MODULE) {
        /* for the modules, we compile then run to be able to set
           import.meta */
        value = context->Eval((const char*)buffer, bufferLength, filename,
                      evalFlags | JS_EVAL_FLAG_COMPILE_ONLY);
        if (!JS_IsException(value)) {
            jsModuleSetImportMeta(context, value, TRUE, TRUE);
            value = context->EvalFunction(value);
        }
        value = jsStdAwait(context, value);
    } else {
        value = context->Eval((const char*)buffer, bufferLength, filename, evalFlags);
    }
    if (JS_IsException(value)) {
        jsStdDumpError(context);
        returnValue = -1;
    } else {
        returnValue = 0;
    }
    context->FreeValue(value);
    return returnValue;
}

static int evalFile(JSContext *context, const char *filename, int module, int strict)
{
    uint8_t *buffer;
    int returnValue, evalFlags;
    size_t bufferLength;

    buffer = jsLoadFile(context, &bufferLength, filename);
    if (!buffer) {
        perror(filename);
        exit(1);
    }

    if (module < 0) {
        module = (hasSuffix(filename, ".mjs") ||
                  JS_DetectModule((const char *)buffer, bufferLength));
    }
    if (module) {
        evalFlags = JS_EVAL_TYPE_MODULE;
    } else {
        evalFlags = JS_EVAL_TYPE_GLOBAL;
        if (strict)
            evalFlags |= JS_EVAL_FLAG_STRICT;
    }
    returnValue = evalBuffer(context, buffer, bufferLength, filename, evalFlags);
    jsFree(context, buffer);
    return returnValue;
}

/* also used to initialize the worker context */
static JSContext *JS_NewCustomContext(JSRuntime *runtime)
{
    JSContext *context;
    context = runtime->NewContext();
    if (!context)
        return NULL;
    /* system modules */
    jsInitializeModuleStd(context, "std");
    jsInitializeModuleOs(context, "os");
#ifdef CONFIG_TEMPORAL_INTL
    if (enableExperimental) {
        context->AddIntrinsicTemporal();
        context->AddIntrinsicIntl();
    }
#endif
    return context;
}

#if defined(__APPLE__)
#define MALLOC_OVERHEAD  0
#else
#define MALLOC_OVERHEAD  8
#endif

struct traceMallocData {
    uint8_t *base;
};

static inline unsigned long long jsTraceMallocPointerOffset(uint8_t *pointer,
                                                struct traceMallocData *dp)
{
    return pointer - dp->base;
}

/* default memory allocation functions with memory limitation */
static size_t jsTraceMallocUsableSize(JSMallocState *s, const void *pointer)
{
    (void)s;
#if defined(__APPLE__)
    return mallocSize(pointer);
#elif defined(_WIN32)
    return _msize((void *)pointer);
#elif defined(__EMSCRIPTEN__)
    return 0;
#elif defined(__linux__) || defined(__GLIBC__)
    return malloc_usable_size((void *)pointer);
#else
    /* change this to `return 0;` if compilation fails */
    return malloc_usable_size((void *)pointer);
#endif
}

static void
#ifdef _WIN32
/* mingw printf is used */
__attribute__((format(gnu_printf, 2, 3)))
#else
__attribute__((format(printf, 2, 3)))
#endif
    jsTraceMallocPrintf(JSMallocState *s, const char *format, ...)
{
    va_list ap;
    int c;

    va_start(ap, format);
    while ((c = *format++) != '\0') {
        if (c == '%') {
            /* only handle %p and %zd */
            if (*format == 'p') {
                uint8_t *pointer = (uint8_t *)va_arg(ap, void *);
                if (pointer == NULL) {
                    printf("NULL");
                } else {
                    printf("H%+06lld.%zd",
                           jsTraceMallocPointerOffset(pointer, (struct traceMallocData *)s->opaque),
                           jsTraceMallocUsableSize(s, pointer));
                }
                format++;
                continue;
            }
            if (format[0] == 'z' && format[1] == 'd') {
                size_t sz = va_arg(ap, size_t);
                printf("%zd", sz);
                format += 2;
                continue;
            }
        }
        putc(c, stdout);
    }
    va_end(ap);
}

static void jsTraceMallocInitialize(struct traceMallocData *s)
{
    free(s->base = (uint8_t*)malloc(8));
}

static void *jsTraceMalloc(JSMallocState *s, size_t size)
{
    void *pointer;

    /* Do not allocate zero bytes: behavior is platform dependent */
    assert(size != 0);

    if (unlikely(s->mallocSize + size > s->mallocLimit))
        return NULL;
    pointer = malloc(size);
    jsTraceMallocPrintf(s, "A %zd -> %p\n", size, pointer);
    if (pointer) {
        s->mallocCount++;
        s->mallocSize += jsTraceMallocUsableSize(s, pointer) + MALLOC_OVERHEAD;
    }
    return pointer;
}

static void jsTraceFree(JSMallocState *s, void *pointer)
{
    if (!pointer)
        return;

    jsTraceMallocPrintf(s, "F %p\n", pointer);
    s->mallocCount--;
    s->mallocSize -= jsTraceMallocUsableSize(s, pointer) + MALLOC_OVERHEAD;
    free(pointer);
}

static void *jsTraceReallocate(JSMallocState *s, void *pointer, size_t size)
{
    size_t old_size;

    if (!pointer) {
        if (size == 0)
            return NULL;
        return jsTraceMalloc(s, size);
    }
    old_size = jsTraceMallocUsableSize(s, pointer);
    if (size == 0) {
        jsTraceMallocPrintf(s, "R %zd %p\n", size, pointer);
        s->mallocCount--;
        s->mallocSize -= old_size + MALLOC_OVERHEAD;
        free(pointer);
        return NULL;
    }
    if (s->mallocSize + size - old_size > s->mallocLimit)
        return NULL;

    jsTraceMallocPrintf(s, "R %zd %p", size, pointer);

    pointer = realloc(pointer, size);
    jsTraceMallocPrintf(s, " -> %p\n", pointer);
    if (pointer) {
        s->mallocSize += jsTraceMallocUsableSize(s, pointer) - old_size;
    }
    return pointer;
}

static const JSMallocFunctions traceMf = {
    jsTraceMalloc,
    jsTraceFree,
    jsTraceReallocate,
    jsTraceMallocUsableSize,
};

static size_t getSuffixedSize(const char *str)
{
    char *p;
    size_t v;
    v = (size_t)strtod(str, &p);
    switch(*p) {
    case 'G':
        v <<= 30;
        break;
    case 'M':
        v <<= 20;
        break;
    case 'k':
    case 'K':
        v <<= 10;
        break;
    default:
        if (*p != '\0') {
            fprintf(stderr, "qjs: invalid suffix: %s\n", p);
            exit(1);
        }
        break;
    }
    return v;
}

#define PROG_NAME "qjs"

void help(void)
{
    printf("QuickJS version " CONFIG_VERSION "\n"
           "usage: " PROG_NAME " [options] [file [args]]\n"
           "-h  --help         list options\n"
           "-e  --eval EXPR    evaluate EXPR\n"
           "-i  --interactive  go to interactive mode\n"
           "-m  --module       load as ES6 module (default=autodetect)\n"
           "    --script       load as ES6 script (default=autodetect)\n"
           "    --strict       force strict mode\n"
           "-I  --include file include an additional file\n"
           "    --std          make 'std' and 'os' available to the loaded script\n"
           "-T  --trace        trace memory allocation\n"
           "-d  --dump         dump the memory usage stats\n"
           "    --memory-limit n  limit the memory usage to 'n' bytes (SI suffixes allowed)\n"
           "    --stack-size n    limit the stack size to 'n' bytes (SI suffixes allowed)\n"
           "    --no-unhandled-rejection  ignore unhandled promise rejections\n"
           "-s                    strip all the debug info\n"
           "    --strip-source    strip the source code\n"
#ifdef CONFIG_TEMPORAL_INTL
           "    --experimental    enable experimental Temporal and Intl support\n"
#endif
           "-q  --quit         just instantiate the interpreter and quit\n");
    exit(1);
}

/* the engine records a broken invariant instead of aborting: fail the run on exit */
static void reportAssertFailures(void)
{
    if (jsAssertFailureCount() != 0) {
        fprintf(stderr, "%lu assertion(s) failed, first: %s\n",
                jsAssertFailureCount(), jsAssertFirstFailure());
        fflush(NULL);
        _Exit(1);
    }
}

int main(int argumentCount, char **argumentValues)
{
    atexit(reportAssertFailures);
    JSRuntime *runtime;
    JSContext *context;
    struct traceMallocData traceData = { NULL };
    int optind;
    char *expression = NULL;
    int interactive = 0;
    int dumpMemory = 0;
    int traceMemory = 0;
    int emptyRun = 0;
    int module = -1;
    int strict = 0;
    int loadStd = 0;
    int dumpUnhandledPromiseRejection = 1;
    size_t memoryLimit = 0;
    char *includeList[32];
    int i, includeCount = 0;
    int stripFlags = 0;
    size_t stackSize = 0;
    int code;

    /* cannot use getopt because we want to pass the command line to
       the script */
    optind = 1;
    while (optind < argumentCount && *argumentValues[optind] == '-') {
        char *argument = argumentValues[optind] + 1;
        const char *longopt = "";
        /* a single - is not an option, it also stops argument scanning */
        if (!*argument)
            break;
        optind++;
        if (*argument == '-') {
            longopt = argument + 1;
            argument += strlen(argument);
            /* -- stops argument scanning */
            if (!*longopt)
                break;
        }
        for (; *argument || *longopt; longopt = "") {
            char opt = *argument;
            if (opt)
                argument++;
            if (opt == 'h' || opt == '?' || !strcmp(longopt, "help")) {
                help();
                continue;
            }
            if (opt == 'e' || !strcmp(longopt, "eval")) {
                if (*argument) {
                    expression = argument;
                    break;
                }
                if (optind < argumentCount) {
                    expression = argumentValues[optind++];
                    break;
                }
                fprintf(stderr, "qjs: missing expression for -e\n");
                exit(2);
            }
            if (opt == 'I' || !strcmp(longopt, "include")) {
                if (optind >= argumentCount) {
                    fprintf(stderr, "expecting filename");
                    exit(1);
                }
                if (includeCount >= countof(includeList)) {
                    fprintf(stderr, "too many included files");
                    exit(1);
                }
                includeList[includeCount++] = argumentValues[optind++];
                continue;
            }
            if (opt == 'i' || !strcmp(longopt, "interactive")) {
                interactive++;
                continue;
            }
            if (opt == 'm' || !strcmp(longopt, "module")) {
                module = 1;
                continue;
            }
            if (!strcmp(longopt, "script")) {
                module = 0;
                continue;
            }
            if (!strcmp(longopt, "strict")) {
                strict = 1;
                continue;
            }
            if (opt == 'd' || !strcmp(longopt, "dump")) {
                dumpMemory++;
                continue;
            }
            if (opt == 'T' || !strcmp(longopt, "trace")) {
                traceMemory++;
                continue;
            }
            if (!strcmp(longopt, "std")) {
                loadStd = 1;
                continue;
            }
            if (!strcmp(longopt, "no-unhandled-rejection")) {
                dumpUnhandledPromiseRejection = 0;
                continue;
            }
#ifdef CONFIG_TEMPORAL_INTL
            if (!strcmp(longopt, "experimental")) {
                enableExperimental = TRUE;
                continue;
            }
#endif     
            if (opt == 'q' || !strcmp(longopt, "quit")) {
                emptyRun++;
                continue;
            }
            if (!strcmp(longopt, "memory-limit")) {
                if (optind >= argumentCount) {
                    fprintf(stderr, "expecting memory limit");
                    exit(1);
                }
                memoryLimit = getSuffixedSize(argumentValues[optind++]);
                continue;
            }
            if (!strcmp(longopt, "stack-size")) {
                if (optind >= argumentCount) {
                    fprintf(stderr, "expecting stack size");
                    exit(1);
                }
                stackSize = getSuffixedSize(argumentValues[optind++]);
                continue;
            }
            if (opt == 's') {
                stripFlags = JS_STRIP_DEBUG;
                continue;
            }
            if (!strcmp(longopt, "strip-source")) {
                stripFlags = JS_STRIP_SOURCE;
                continue;
            }
            if (opt) {
                fprintf(stderr, "qjs: unknown option '-%c'\n", opt);
            } else {
                fprintf(stderr, "qjs: unknown option '--%s'\n", longopt);
            }
            help();
        }
    }

    if (traceMemory) {
        jsTraceMallocInitialize(&traceData);
        runtime = JS_NewRuntime2(&traceMf, &traceData, NULL);
    } else {
        runtime = JS_NewRuntime();
        if (runtime && getenv("QJS_VMOPT")) runtime->vmOpt = atoi(getenv("QJS_VMOPT"));
        if (runtime && getenv("QJS_IRDUMP")) runtime->dumpIr = 1;
    }
    if (!runtime) {
        fprintf(stderr, "qjs: cannot allocate JS runtime\n");
        exit(2);
    }
    if (memoryLimit != 0)
        runtime->SetMemoryLimit(memoryLimit);
    if (stackSize != 0)
        runtime->SetMaxStackSize(stackSize);
    runtime->SetStripInfo(stripFlags);
    jsStdSetWorkerNewContextFunction(JS_NewCustomContext);
    jsStdInitializeHandlers(runtime);
    context = JS_NewCustomContext(runtime);
    if (!context) {
        fprintf(stderr, "qjs: cannot allocate JS context\n");
        exit(2);
    }

    /* loader for ES6 modules */
    runtime->SetModuleLoaderFunc2(NULL, jsModuleLoader, jsModuleCheckAttributes, NULL);

    if (dumpUnhandledPromiseRejection) {
        runtime->SetHostPromiseRejectionTracker(jsStdPromiseRejectionTracker,
                                          NULL);
    }

    if (!emptyRun) {
        jsStdAddHelpers(context, argumentCount - optind, argumentValues + optind);

        /* make 'std' and 'os' visible to non module code */
        if (loadStd) {
            const char *str = "import * as std from 'std';\n"
                "import * as os from 'os';\n"
                "globalThis.std = std;\n"
                "globalThis.os = os;\n";
            evalBuffer(context, str, strlen(str), "<input>", JS_EVAL_TYPE_MODULE);
        }

        for(i = 0; i < includeCount; i++) {
            if (evalFile(context, includeList[i], 0, strict))
                goto fail;
        }

        if (expression) {
            int evalFlags;
            if (module > 0) {
                evalFlags = JS_EVAL_TYPE_MODULE;
            } else {
                evalFlags = JS_EVAL_TYPE_GLOBAL;
                if (strict)
                    evalFlags |= JS_EVAL_FLAG_STRICT;
            }
            if (evalBuffer(context, expression, strlen(expression), "<cmdline>", evalFlags))
                goto fail;
        } else
        if (optind >= argumentCount) {
            /* interactive mode */
            interactive = 1;
        } else {
            const char *filename;
            filename = argumentValues[optind];
            if (evalFile(context, filename, module, strict))
                goto fail;
        }
        if (interactive) {
            runtime->SetHostPromiseRejectionTracker(NULL, NULL);
            jsStdEvalBinary(context, qjsc_repl, qjsc_repl_size, 0);
        }
        jsStdLoop(context);
        if (runtime->HasFatalError())
            goto fail;
    }

    if (dumpMemory) {
        JSMemoryUsage stats;
        runtime->ComputeMemoryUsage(&stats);
        JS_DumpMemoryUsage(runtime->GetRuntimePal(), &stats, runtime);
    }
    if (getenv("QJS_VMSTAT")) JS_VMDumpStats(runtime);
    jsStdFreeHandlers(runtime);
    JS_FreeContext(context);
    runtime->FreeRuntime();

    if (emptyRun && dumpMemory) {
        clock_t t[5];
        double best[5];
        int i, j;
        for (i = 0; i < 100; i++) {
            t[0] = clock();
            runtime = JS_NewRuntime();
            if (runtime && getenv("QJS_VMOPT")) runtime->vmOpt = atoi(getenv("QJS_VMOPT"));
        if (runtime && getenv("QJS_IRDUMP")) runtime->dumpIr = 1;
            t[1] = clock();
            context = runtime->NewContext();
            t[2] = clock();
            JS_FreeContext(context);
            t[3] = clock();
            runtime->FreeRuntime();
            t[4] = clock();
            for (j = 4; j > 0; j--) {
                double ms = 1000.0 * (t[j] - t[j - 1]) / CLOCKS_PER_SEC;
                if (i == 0 || best[j] > ms)
                    best[j] = ms;
            }
        }
        printf("\nInstantiation times (ms): %.3f = %.3f+%.3f+%.3f+%.3f\n",
               best[1] + best[2] + best[3] + best[4],
               best[1], best[2], best[3], best[4]);
    }
    return 0;
 fail:
    code = runtime->HasFatalError() ? runtime->GetFatalErrorCode() : 1;
    jsStdFreeHandlers(runtime);
    JS_FreeContext(context);
    runtime->FreeRuntime();
    return code;
}
