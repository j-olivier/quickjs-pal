/*
 * QuickJS command line compiler
 *
 * Copyright (c) 2018-2021 Fabrice Bellard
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
#if !defined(_WIN32)
#include <sys/wait.h>
#endif
#if defined(_MSC_VER)
/* provide POSIX emulation for MSVC */
#include "libc/win32-compat.h"
#endif

#include "util/cutils.h"
#include "libc/libc.h"
#define JS_HOST_BUILD
#include "internal.h"

typedef struct {
    char *name;
    char *short_name;
    int flags;
} namelistEntryT;

typedef struct namelistT {
    namelistEntryT *array;
    int count;
    int size;
} namelistT;

typedef struct {
    const char *option_name;
    const char *initializeName;
} FeatureEntry;

static namelistT cnameList;
static namelistT cmoduleList;
static namelistT initializeModuleList;
static uint64_t featureBitmap;
static FILE *outfile;
static BOOL byteSwap;
static BOOL dynamicExport;
#ifdef CONFIG_TEMPORAL_INTL
static BOOL enableExperimental;
#endif
static const char *cIdentifierPrefix = "qjsc_";

#define FE_ALL (-1)

static const FeatureEntry featureList[] = {
    { "date", "Date" },
    { "eval", "Eval" },
    { "string-normalize", "StringNormalize" },
    { "regexp", "RegExp" },
    { "json", "JSON" },
    { "proxy", "Proxy" },
    { "map", "MapSet" },
    { "typedarray", "TypedArrays" },
    { "promise", "Promise" },
#define FE_MODULE_LOADER 9
    { "module-loader", NULL },
    { "weakref", "WeakRef" },
};

void namelistAdd(namelistT *lp, const char *name, const char *short_name,
                  int flags)
{
    namelistEntryT *e;
    if (lp->count == lp->size) {
        size_t newsize = lp->size + (lp->size >> 1) + 4;
        namelistEntryT *a =
            (namelistEntryT*)realloc(lp->array, sizeof(lp->array[0]) * newsize);
        /* XXX: check for realloc failure */
        lp->array = a;
        lp->size = newsize;
    }
    e =  &lp->array[lp->count++];
    e->name = strdup(name);
    if (short_name)
        e->short_name = strdup(short_name);
    else
        e->short_name = NULL;
    e->flags = flags;
}

void namelistFree(namelistT *lp)
{
    while (lp->count > 0) {
        namelistEntryT *e = &lp->array[--lp->count];
        free(e->name);
        free(e->short_name);
    }
    free(lp->array);
    lp->array = NULL;
    lp->size = 0;
}

namelistEntryT *namelistFind(namelistT *lp, const char *name)
{
    int i;
    for(i = 0; i < lp->count; i++) {
        namelistEntryT *e = &lp->array[i];
        if (!strcmp(e->name, name))
            return e;
    }
    return NULL;
}

static void getCName(char *buffer, size_t buf_size, const char *file)
{
    const char *p, *r;
    size_t length, i;
    int c;
    char *q;

    p = strrchr(file, '/');
    if (!p)
        p = file;
    else
        p++;
    r = strrchr(p, '.');
    if (!r)
        length = strlen(p);
    else
        length = r - p;
    pstrcpy(buffer, buf_size, cIdentifierPrefix);
    q = buffer + strlen(buffer);
    for(i = 0; i < length; i++) {
        c = p[i];
        if (!((c >= '0' && c <= '9') ||
              (c >= 'A' && c <= 'Z') ||
              (c >= 'a' && c <= 'z'))) {
            c = '_';
        }
        if ((q - buffer) < buf_size - 1)
            *q++ = c;
    }
    *q = '\0';
}

static void dump_hex(FILE *f, const uint8_t *buffer, size_t length)
{
    size_t i, col;
    col = 0;
    for(i = 0; i < length; i++) {
        fprintf(f, " 0x%02x,", buffer[i]);
        if (++col == 8) {
            fprintf(f, "\n");
            col = 0;
        }
    }
    if (col != 0)
        fprintf(f, "\n");
}

enum class CNameTypeEnum {
    CNAME_TYPE_SCRIPT,
    CNAME_TYPE_MODULE,
    CNAME_TYPE_DATA_MODULE,
};

static void outputObjectCode(JSContext *context,
                               FILE *fo, JSValueConst object, const char *cName,
                               CNameTypeEnum cNameType)
{
    uint8_t *out_buf;
    size_t outBufferLength;
    int flags;

    if (cNameType == CNameTypeEnum::CNAME_TYPE_DATA_MODULE)
        flags = 0;
    else
        flags = JS_WRITE_OBJ_BYTECODE;
    if (byteSwap)
        flags |= JS_WRITE_OBJ_BSWAP;
    out_buf = context->WriteObject(&outBufferLength, object, flags);
    if (!out_buf) {
        jsStdDumpError(context);
        exit(1);
    }

    namelistAdd(&cnameList, cName, NULL, (int)cNameType);

    fprintf(fo, "const uint32_t %s_size = %u;\n\n",
            cName, (unsigned int)outBufferLength);
    fprintf(fo, "const uint8_t %s[%u] = {\n",
            cName, (unsigned int)outBufferLength);
    dump_hex(fo, out_buf, outBufferLength);
    fprintf(fo, "};\n\n");

    jsFree(context, out_buf);
}

static int jsModuleDummyInitialize(JSContext *context, JSModuleDef *m)
{
    /* should never be called when compiling JS code */
    abort();
}

static void findUniqueCname(char *cname, size_t cnameSize)
{
    char cname1[1024];
    int suffixNumber;
    size_t length, max_len;
    assert(cnameSize >= 32);
    /* find a C name not matching an existing module C name by
       adding a numeric suffix */
    length = strlen(cname);
    max_len = cnameSize - 16;
    if (length > max_len)
        cname[max_len] = '\0';
    suffixNumber = 1;
    for(;;) {
        snprintf(cname1, sizeof(cname1), "%s_%d", cname, suffixNumber);
        if (!namelistFind(&cnameList, cname1))
            break;
        suffixNumber++;
    }
    pstrcpy(cname, cnameSize, cname1);
}

JSModuleDef *jscModuleLoader(JSContext *context,
                               const char *module_name, void *opaque,
                               JSValueConst attributes)
{
    JSModuleDef *m;
    namelistEntryT *e;

    /* check if it is a declared C or system module */
    e = namelistFind(&cmoduleList, module_name);
    if (e) {
        /* add in the static init module list */
        namelistAdd(&initializeModuleList, e->name, e->short_name, 0);
        /* create a dummy module */
        m = context->NewCModule(CString::FromNul(module_name, CSTRING_MAX_LEN), jsModuleDummyInitialize);
    } else if (hasSuffix(module_name, ".so")) {
        fprintf(stderr, "Warning: binary module '%s' will be dynamically loaded\n", module_name);
        /* create a dummy module */
        m = context->NewCModule(CString::FromNul(module_name, CSTRING_MAX_LEN), jsModuleDummyInitialize);
        /* the resulting executable will export its symbols for the
           dynamic library */
        dynamicExport = TRUE;
    } else {
        size_t bufferLength;
        uint8_t *buffer;
        char cname[1024];
        int type;
        JSValue value;
        
        type = jsModuleImportType(context, attributes);
        if (type < 0)
            return NULL;

        buffer = jsLoadFile(context, &bufferLength, module_name);
        if (!buffer) {
            context->ThrowReferenceError("could not load module filename '%s'",
                                   module_name);
            return NULL;
        }

        if (type == JS_IMPORT_TYPE_JS) {
            if (hasSuffix(module_name, ".json"))
                type = JS_IMPORT_TYPE_JSON;
        }
        
        switch(type) {
        case JS_IMPORT_TYPE_JS:
            value = context->Eval((char *)buffer, bufferLength, module_name,
                          JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
            break;
        case JS_IMPORT_TYPE_JSON:
        case JS_IMPORT_TYPE_JSON5:
            {
                int flags;
                if (type == JS_IMPORT_TYPE_JSON5)
                    flags = JS_PARSE_JSON_EXT;
                else
                    flags = 0;
                value = context->ParseJSON2((char *)buffer, bufferLength, module_name, flags);
            }
            break;
        case JS_IMPORT_TYPE_TEXT:
            value = context->NewStringLen((char *)buffer, bufferLength);
            break;
        case JS_IMPORT_TYPE_BYTES:
            value = context->NewUint8ArrayCopy2((uint8_t *)buffer, bufferLength, TRUE);
            break;
        default:
            value = context->ThrowInternalError("unhandled import type");
            break;
        }
        jsFree(context, buffer);
        if (JS_IsException(value))
            return NULL;

        if (type == JS_IMPORT_TYPE_JS) {
            getCName(cname, sizeof(cname), module_name);
            if (namelistFind(&cnameList, cname)) {
                findUniqueCname(cname, sizeof(cname));
            }
            outputObjectCode(context, outfile, value, cname, CNameTypeEnum::CNAME_TYPE_MODULE);
            
            /* the module is already referenced, so we must free it */
            m = (JSModuleDef *)value.asPointer();
            context->FreeValue(value);
        } else {
            /* create a dummy module */
            m = context->NewCModule(CString::FromNul(module_name, CSTRING_MAX_LEN), jsModuleDummyInitialize);
            if (!m) {
                context->FreeValue(value);
                return NULL;
            }

            getCName(cname, sizeof(cname), module_name);
            if (namelistFind(&cnameList, cname)) {
                findUniqueCname(cname, sizeof(cname));
            }

            /* output the module name */
            fprintf(outfile, "static const uint8_t %s_module_name[] = {\n",
                    cname);
            dump_hex(outfile, (const uint8_t *)module_name, strlen(module_name) + 1);
            fprintf(outfile, "};\n\n");

            outputObjectCode(context, outfile, value, cname, CNameTypeEnum::CNAME_TYPE_DATA_MODULE);
            context->FreeValue(value);
        }
    }
    return m;
}

static void compileFile(JSContext *context, FILE *fo,
                         const char *filename,
                         const char *cName1,
                         int module)
{
    uint8_t *buffer;
    char cName[1024];
    int evalFlags;
    JSValue object;
    size_t bufferLength;

    buffer = jsLoadFile(context, &bufferLength, filename);
    if (!buffer) {
        fprintf(stderr, "Could not load '%s'\n", filename);
        exit(1);
    }
    evalFlags = JS_EVAL_FLAG_COMPILE_ONLY;
    if (module < 0) {
        module = (hasSuffix(filename, ".mjs") ||
                  JS_DetectModule((const char *)buffer, bufferLength));
    }
    if (module)
        evalFlags |= JS_EVAL_TYPE_MODULE;
    else
        evalFlags |= JS_EVAL_TYPE_GLOBAL;
    object = context->Eval((const char *)buffer, bufferLength, filename, evalFlags);
    if (JS_IsException(object)) {
        jsStdDumpError(context);
        exit(1);
    }
    jsFree(context, buffer);
    if (cName1) {
        pstrcpy(cName, sizeof(cName), cName1);
    } else {
        getCName(cName, sizeof(cName), filename);
        if (namelistFind(&cnameList, cName)) {
            findUniqueCname(cName, sizeof(cName));
        }
    }
    outputObjectCode(context, fo, object, cName, CNameTypeEnum::CNAME_TYPE_SCRIPT);
    context->FreeValue(object);
}

static const char mainCTemplate1[] =
    "int main(int argc, char **argv)\n"
    "{\n"
    "  JSRuntime *rt;\n"
    "  JSContext *ctx;\n"
    "  rt = JS_NewRuntime();\n"
    "  jsStdSetWorkerNewContextFunction(JS_NewCustomContext);\n"
    "  jsStdInitializeHandlers(rt);\n"
    ;

static const char mainCTemplate2[] =
    "  jsStdLoop(ctx);\n"
    "  jsStdFreeHandlers(rt);\n"
    "  JS_FreeContext(ctx);\n"
    "  rt->FreeRuntime();\n"
    "  return 0;\n"
    "}\n";

#define PROG_NAME "qjsc"

void help(void)
{
    printf("QuickJS Compiler version " CONFIG_VERSION "\n"
           "usage: " PROG_NAME " [options] [files]\n"
           "\n"
           "options are:\n"
           "-c          only output bytecode to a C file\n"
           "-e          output main() and bytecode to a C file (default = executable output)\n"
           "-o output   set the output filename\n"
           "-N cname    set the C name of the generated data\n"
           "-m          compile as Javascript module (default=autodetect)\n"
           "-D module_name         compile a dynamically loaded module or worker\n"
           "-M module_name[,cname] add initialization code for an external C module\n"
           "-x          byte swapped output\n"
           "-p prefix   set the prefix of the generated C names\n"
           "-S n        set the maximum stack size to 'n' bytes (default=%d)\n"
           "-s             strip all the debug info\n"
           "--keep-source  keep the source code\n"
#ifdef CONFIG_TEMPORAL_INTL
           "--experimental enable experimental Temporal and Intl support\n"
#endif
           , JS_DEFAULT_STACK_SIZE);
#ifdef CONFIG_LTO
    {
        int i;
        printf("-flto       use link time optimization\n");
        printf("-fno-[");
        for(i = 0; i < countof(featureList); i++) {
            if (i != 0)
                printf("|");
            printf("%s", featureList[i].option_name);
        }
        printf("]\n"
               "            disable selected language features (smaller code size)\n");
    }
#endif
    exit(1);
}

#if defined(CONFIG_CC) && !defined(_WIN32)

int execCmd(char **argumentValues)
{
    int pid, status, returnValue;

    pid = fork();
    if (pid == 0) {
        execvp(argumentValues[0], argumentValues);
        exit(1);
    }

    for(;;) {
        returnValue = waitpid(pid, &status, 0);
        if (returnValue == pid && WIFEXITED(status))
            break;
    }
    return WEXITSTATUS(status);
}

static int outputExecutable(const char *outFilename, const char *cfilename,
                             BOOL useLto, BOOL verbose, const char *exename)
{
    const char *argumentValues[64];
    const char **argument, *bnSuffix, *ltoSuffix;
    char libjsname[1024];
    char exeDirectory[1024], incrementDirectory[1024], libDirectory[1024], buffer[1024], *p;
    int returnValue;

    /* get the directory of the executable */
    pstrcpy(exeDirectory, sizeof(exeDirectory), exename);
    p = strrchr(exeDirectory, '/');
    if (p) {
        *p = '\0';
    } else {
        pstrcpy(exeDirectory, sizeof(exeDirectory), ".");
    }

    /* if 'src/quickjs.h' is present next to the executable, we use the
       source tree as include directory and the executable directory as
       lib directory */
    snprintf(buffer, sizeof(buffer), "%s/src/quickjs.h", exeDirectory);
    if (access(buffer, R_OK) == 0) {
        snprintf(incrementDirectory, sizeof(incrementDirectory), "%s/src", exeDirectory);
        pstrcpy(libDirectory, sizeof(libDirectory), exeDirectory);
    } else {
        snprintf(incrementDirectory, sizeof(incrementDirectory), "%s/include/quickjs", CONFIG_PREFIX);
        snprintf(libDirectory, sizeof(libDirectory), "%s/lib/quickjs", CONFIG_PREFIX);
    }

    ltoSuffix = "";
    bnSuffix = "";

    argument = argumentValues;
    *argument++ = CONFIG_CC;
    *argument++ = "-O2";
    *argument++ = "-std=gnu++17";
    *argument++ = "-fno-exceptions";
    *argument++ = "-fno-rtti";
#ifdef CONFIG_LTO
    if (useLto) {
        *argument++ = "-flto";
        ltoSuffix = ".lto";
    }
#endif
    /* XXX: use the executable path to find the includes files and
       libraries */
    *argument++ = "-D";
    *argument++ = "_GNU_SOURCE";
#ifdef CONFIG_TEMPORAL_INTL
    if (enableExperimental) {
        *argument++ = "-D";
        *argument++ = "CONFIG_TEMPORAL_INTL";
    }
#endif
    *argument++ = "-I";
    *argument++ = incrementDirectory;
    *argument++ = "-o";
    *argument++ = outFilename;
    if (dynamicExport)
        *argument++ = "-rdynamic";
    *argument++ = cfilename;
    snprintf(libjsname, sizeof(libjsname), "%s/libquickjs%s%s.a",
             libDirectory, bnSuffix, ltoSuffix);
    *argument++ = libjsname;
    *argument++ = "-lm";
    *argument++ = "-ldl";
    *argument++ = "-lpthread";
    *argument = NULL;

    if (verbose) {
        for(argument = argumentValues; *argument != NULL; argument++)
            printf("%s ", *argument);
        printf("\n");
    }

    returnValue = execCmd((char **)argumentValues);
    unlink(cfilename);
    return returnValue;
}
#else
static int outputExecutable(const char *outFilename, const char *cfilename,
                             BOOL useLto, BOOL verbose, const char *exename)
{
    fprintf(stderr, "Executable output is not supported for this target\n");
    exit(1);
    return 0;
}
#endif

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

enum class OutputTypeEnum {
    OUTPUT_C,
    OUTPUT_C_MAIN,
    OUTPUT_EXECUTABLE,
};

static const char *getShortOptarg(int *poptind, int opt,
                                    const char *argument, int argumentCount, char **argumentValues)
{
    const char *optarg;
    if (*argument) {
        optarg = argument;
    } else if (*poptind < argumentCount) {
        optarg = argumentValues[(*poptind)++];
    } else {
        fprintf(stderr, "qjsc: expecting parameter for -%c\n", opt);
        exit(1);
    }
    return optarg;
}

int main(int argumentCount, char **argumentValues)
{
    int i, verbose, stripFlags;
    int optind;
    const char *outFilename, *cname;
    char cfilename[1024];
    FILE *fo;
    JSRuntime *runtime;
    JSContext *context;
    BOOL useLto;
    int module;
    OutputTypeEnum output_type;
    size_t stackSize;
    namelistT dynamicModuleList;

    outFilename = NULL;
    output_type = OutputTypeEnum::OUTPUT_EXECUTABLE;
    cname = NULL;
    featureBitmap = FE_ALL;
    module = -1;
    byteSwap = FALSE;
    verbose = 0;
    stripFlags = JS_STRIP_SOURCE;
    useLto = FALSE;
    stackSize = 0;
    memset(&dynamicModuleList, 0, sizeof(dynamicModuleList));

    /* add system modules */
    namelistAdd(&cmoduleList, "std", "std", 0);
    namelistAdd(&cmoduleList, "os", "os", 0);

    optind = 1;
    while (optind < argumentCount && *argumentValues[optind] == '-') {
        char *argument = argumentValues[optind] + 1;
        const char *longopt = "";
        const char *optarg;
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
            if (opt == 'o') {
                outFilename = getShortOptarg(&optind, opt, argument, argumentCount, argumentValues);
                break;
            }
            if (opt == 'c') {
                output_type = OutputTypeEnum::OUTPUT_C;
                continue;
            }
            if (opt == 'e') {
                output_type = OutputTypeEnum::OUTPUT_C_MAIN;
                continue;
            }
            if (opt == 'N') {
                cname = getShortOptarg(&optind, opt, argument, argumentCount, argumentValues);
                break;
            }
            if (opt == 'f') {
                const char *p;
                optarg = getShortOptarg(&optind, opt, argument, argumentCount, argumentValues);
                p = optarg;
                if (!strcmp(p, "lto")) {
                    useLto = TRUE;
                } else if (strstart(p, "no-", &p)) {
                    useLto = TRUE;
                    for(i = 0; i < countof(featureList); i++) {
                        if (!strcmp(p, featureList[i].option_name)) {
                            featureBitmap &= ~((uint64_t)1 << i);
                            break;
                        }
                    }
                    if (i == countof(featureList))
                        goto badFeature;
                } else {
                badFeature:
                    fprintf(stderr, "unsupported feature: %s\n", optarg);
                    exit(1);
                }
                break;
            }
            if (opt == 'm') {
                module = 1;
                continue;
            }
            if (opt == 'M') {
                char *p;
                char path[1024];
                char cname[1024];

                optarg = getShortOptarg(&optind, opt, argument, argumentCount, argumentValues);
                pstrcpy(path, sizeof(path), optarg);
                p = strchr(path, ',');
                if (p) {
                    *p = '\0';
                    pstrcpy(cname, sizeof(cname), p + 1);
                } else {
                    getCName(cname, sizeof(cname), path);
                }
                namelistAdd(&cmoduleList, path, cname, 0);
                break;
            }
            if (opt == 'D') {
                optarg = getShortOptarg(&optind, opt, argument, argumentCount, argumentValues);
                namelistAdd(&dynamicModuleList, optarg, NULL, 0);
                break;
            }
            if (opt == 'x') {
                byteSwap = 1;
                continue;
            }
            if (opt == 'v') {
                verbose++;
                continue;
            }
            if (opt == 'p') {
                cIdentifierPrefix = getShortOptarg(&optind, opt, argument, argumentCount, argumentValues);
                break;
            }
            if (opt == 'S') {
                optarg = getShortOptarg(&optind, opt, argument, argumentCount, argumentValues);
                stackSize = getSuffixedSize(optarg);
                break;
            }
            if (opt == 's') {
                stripFlags = JS_STRIP_DEBUG;
                continue;
            }
            if (!strcmp(longopt, "keep-source")) {
                stripFlags = 0;
                continue;
            }
#ifdef CONFIG_TEMPORAL_INTL
            if (!strcmp(longopt, "experimental")) {
                enableExperimental = TRUE;
                continue;
            }
#endif            
            if (opt) {
                fprintf(stderr, "qjsc: unknown option '-%c'\n", opt);
            } else {
                fprintf(stderr, "qjsc: unknown option '--%s'\n", longopt);
            }
            help();
        }
    }

    if (optind >= argumentCount)
        help();

    if (!outFilename) {
        if (output_type == OutputTypeEnum::OUTPUT_EXECUTABLE) {
            outFilename = "a.out";
        } else {
            outFilename = output_type == OutputTypeEnum::OUTPUT_C ? "out.c" : "out.cpp";
        }
    }

    if (output_type == OutputTypeEnum::OUTPUT_EXECUTABLE) {
#if defined(_WIN32) || defined(__ANDROID__)
        /* XXX: find a /tmp directory ? */
        snprintf(cfilename, sizeof(cfilename), "out%d.cpp", getpid());
#else
        snprintf(cfilename, sizeof(cfilename), "/tmp/out%d.cpp", getpid());
#endif
    } else {
        pstrcpy(cfilename, sizeof(cfilename), outFilename);
    }

    fo = fopen(cfilename, "w");
    if (!fo) {
        perror(cfilename);
        exit(1);
    }
    outfile = fo;

    runtime = JS_NewRuntime();
    if (runtime && getenv("QJS_IRDUMP")) runtime->dumpIr = 1;
    context = runtime->NewContext();

    runtime->SetStripInfo(stripFlags);

    /* loader for ES6 modules */
    runtime->SetModuleLoaderFunc2(NULL, jscModuleLoader, NULL, NULL);

    fprintf(fo, "/* File generated automatically by the QuickJS compiler. */\n"
            "\n"
            );

    if (output_type != OutputTypeEnum::OUTPUT_C) {
        fprintf(fo, "#include \"libc/libc.h\"\n"
                "#define JS_HOST_BUILD\n"
                "#include \"internal.h\"\n"
                "\n"
                );
    } else {
        fprintf(fo, "#include <inttypes.h>\n"
                "\n"
                );
    }

    for(i = optind; i < argumentCount; i++) {
        const char *filename = argumentValues[i];
        compileFile(context, fo, filename, cname, module);
        cname = NULL;
    }

    for(i = 0; i < dynamicModuleList.count; i++) {
        if (!jscModuleLoader(context, dynamicModuleList.array[i].name, NULL, JS_UNDEFINED)) {
            fprintf(stderr, "Could not load dynamic module '%s'\n",
                    dynamicModuleList.array[i].name);
            exit(1);
        }
    }

    if (output_type != OutputTypeEnum::OUTPUT_C) {
        for(i = 0; i < initializeModuleList.count; i++) {
            fprintf(fo, "extern \"C\" JSModuleDef *js_init_module_%s(JSContext *ctx, const char *name);\n",
                    initializeModuleList.array[i].short_name);
        }
        fprintf(fo,
                "static JSContext *JS_NewCustomContext(JSRuntime *rt)\n"
                "{\n"
                "  JSContext *ctx = rt->NewContextRaw();\n"
                "  if (!ctx)\n"
                "    return NULL;\n");
        /* add the basic objects */
        fprintf(fo, "  ctx->AddIntrinsicBaseObjects();\n");
        for(i = 0; i < countof(featureList); i++) {
            if ((featureBitmap & ((uint64_t)1 << i)) &&
                featureList[i].initializeName) {
                fprintf(fo, "  ctx->AddIntrinsic%s();\n",
                        featureList[i].initializeName);
            }
        }
        
#ifdef CONFIG_TEMPORAL_INTL
        if (enableExperimental) {
            fprintf(fo, "  ctx->AddIntrinsicTemporal();\n");
            fprintf(fo, "  ctx->AddIntrinsicIntl();\n");
        }
#endif
        /* add the precompiled modules (XXX: could modify the module
           loader instead) */
        for(i = 0; i < initializeModuleList.count; i++) {
            namelistEntryT *e = &initializeModuleList.array[i];
            /* initialize the static C modules */

            fprintf(fo,
                    "  {\n"
                    "    js_init_module_%s(ctx, \"%s\");\n"
                    "  }\n",
                    e->short_name, e->name);
        }
        for(i = 0; i < cnameList.count; i++) {
            namelistEntryT *e = &cnameList.array[i];
            if (e->flags == (int)CNameTypeEnum::CNAME_TYPE_MODULE) {
                fprintf(fo, "  jsStdEvalBinary(ctx, %s, %s_size, 1);\n",
                        e->name, e->name);
            } else if (e->flags == (int)CNameTypeEnum::CNAME_TYPE_DATA_MODULE) {
                fprintf(fo, "  jsStdEvalBinaryDataModule(ctx, %s, %s_size, (const char *)%s_module_name);\n",
                        e->name, e->name, e->name);
            }
        }
        fprintf(fo,
                "  return ctx;\n"
                "}\n\n");

        fputs(mainCTemplate1, fo);

        if (stackSize != 0) {
            fprintf(fo, "  rt->SetMaxStackSize(%u);\n",
                    (unsigned int)stackSize);
        }

        /* add the module loader if necessary */
        if (featureBitmap & (1 << FE_MODULE_LOADER)) {
            fprintf(fo, "  rt->SetModuleLoaderFunc2(NULL, jsModuleLoader, jsModuleCheckAttributes, NULL);\n");
        }

        fprintf(fo,
                "  ctx = JS_NewCustomContext(rt);\n"
                "  jsStdAddHelpers(ctx, argc, argv);\n");

        for(i = 0; i < cnameList.count; i++) {
            namelistEntryT *e = &cnameList.array[i];
            if (e->flags == (int)CNameTypeEnum::CNAME_TYPE_SCRIPT) {
                fprintf(fo, "  jsStdEvalBinary(ctx, %s, %s_size, 0);\n",
                        e->name, e->name);
            }
        }
        fputs(mainCTemplate2, fo);
    }

    JS_FreeContext(context);
    runtime->FreeRuntime();

    fclose(fo);

    if (output_type == OutputTypeEnum::OUTPUT_EXECUTABLE) {
        return outputExecutable(outFilename, cfilename, useLto, verbose,
                                 argumentValues[0]);
    }
    namelistFree(&cnameList);
    namelistFree(&cmoduleList);
    namelistFree(&initializeModuleList);
    return 0;
}
