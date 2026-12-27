/*
 * QuickJS C library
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
#include "util/jsassert.h"
#if !defined(_MSC_VER)
#include <unistd.h>
#endif
#include <errno.h>
#include <fcntl.h>
#if !defined(_MSC_VER)
#include <sys/time.h>
#endif
#include <time.h>
#include <signal.h>
#include <limits.h>
#include <sys/stat.h>
#if !defined(_MSC_VER)
#include <dirent.h>
#endif
#if defined(_WIN32)
#include <windows.h>
#include <conio.h>
#if !defined(_MSC_VER)
#include <utime.h>
#endif
#if defined(_MSC_VER)
/* provide POSIX emulation for MSVC */
#include "libc/win32-compat.h"
#endif
#else
#include <dlfcn.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <poll.h>

#if defined(__FreeBSD__)
extern char **environ;
#endif

#if defined(__APPLE__) || defined(__FreeBSD__)
typedef sig_t sighandler_t;
#endif

#if defined(__APPLE__)
#if !defined(environ)
#include <crt_externs.h>
#define environ (*_NSGetEnviron())
#endif
#endif /* __APPLE__ */

#endif

/* enable the os.Worker API. It relies on JSPal thread/mutex. */
#define USE_WORKER

#include "util/cutils.h"
#include "util/list.h"
#include "libc/libc.h"
#include "libc/libc-pal.h"
#define JS_HOST_BUILD
#include "internal.h"
#include "pal/overrides.h"

#if !defined(PATH_MAX)
#define PATH_MAX 4096
#endif

/* TODO:
   - add socket calls
*/

typedef struct {
    struct listHead link;
    int functionDefinition;
    int pollFunctionDefinitionIndex; /* temporary use in js_os_poll() */
    JSValue rwFunction[2];
} JSOSRWHandler;

typedef struct {
    struct listHead link;
    int signatureNumber;
    JSValue func;
} JSOSSignalHandler;

typedef struct {
    struct listHead link;
    int timer_id;
    int64_t timeout;
    JSValue func;
} JSOSTimer;

typedef struct {
    struct listHead link;
    uint8_t *data;
    size_t data_len;
    /* list of SharedArrayBuffers, necessary to free the message */
    uint8_t **sharedArrayBufferTable;
    size_t sharedArrayBufferTableLength;
} JSWorkerMessage;

typedef struct JSWaker {
#ifdef _WIN32
    HANDLE handle;
#else
    int readFunctionDefinition;
    int writeFunctionDefinition;
#endif
} JSWaker;

typedef struct {
    int ref_count;
#ifdef USE_WORKER
    pthread_mutex_t mutex;
#endif
    struct listHead msgQueue; /* list of JSWorkerMessage.link */
    JSWaker waker;
} JSWorkerMessagePipe;

typedef struct {
    struct listHead link;
    JSWorkerMessagePipe *recvPipe;
    JSValue onMessageFunction;
    int pollFunctionDefinitionIndex; /* temporary use in js_os_poll() */
} JSWorkerMessageHandler;

typedef struct {
    struct listHead link;
    JSValue promise;
    JSValue reason;
} JSRejectedPromiseEntry;

typedef struct JSThreadState {
    struct listHead osRwHandlers; /* list of JSOSRWHandler.link */
    struct listHead osSignalHandlers; /* list JSOSSignalHandler.link */
    struct listHead osTimers; /* list of JSOSTimer.link */
    struct listHead portList; /* list of JSWorkerMessageHandler.link */
    struct listHead rejectedPromiseList; /* list of JSRejectedPromiseEntry.link */
    int evalScriptRecurse; /* only used in the main thread */
    int nextTimerId; /* for setTimeout() */
    /* not used in the main thread */
    JSWorkerMessagePipe *recvPipe, *sendPipe;
    /* used by Atomics.notify to wake up other JSRuntimes for
       Atomics.waitAsync() */
    JSWaker atomicsAsyncWaker;
#if !defined(_WIN32)
    struct pollfd *pollFds;
    int pollFdsSize;
#endif    
} JSThreadState;

static uint64_t osPendingSignals;
static int (*osPollFunction)(JSContext *context);

static void jsStdDynamicBufferInitialize(JSContext *context, DynBuf *s)
{
    dynamicBufferInit2(s, context->GetRuntime(), (DynBufReallocFunc *)jsReallocateRuntime);
}

static BOOL myIsdigit(int c)
{
    return (c >= '0' && c <= '9');
}

/* XXX: use 'o' and 'O' for object using JS_PrintValue() ? */
static JSValue jsPrintfInternal(JSContext *context,
                                  int argumentCount, JSValueConst *argumentValues, FILE *fp)
{
    char fmtbuf[32];
    uint8_t cbuf[UTF8_CHAR_LEN_MAX+1];
    JSValue result;
    DynBuf dynamicBuffer;
    const char *formatString = NULL;
    const uint8_t *format, *formatEnd;
    const uint8_t *p;
    char *q;
    int i, c, length, mod;
    size_t formatLength;
    int32_t int32Argument;
    int64_t int64Argument;
    double doubleArgument;
    const char *stringArgument;
    /* Use indirect call to dbuf_printf to prevent gcc warning */
    int (*dynamicBufferPrintfFun)(DynBuf *s, const char *format, ...) = (int (*)(DynBuf *s, const char *format, ...))(void *)dynamicBufferPrintf;

    jsStdDynamicBufferInitialize(context, &dynamicBuffer);

    if (argumentCount > 0) {
        formatString = context->ToCStringLen(&formatLength, argumentValues[0]);
        if (!formatString)
            goto fail;

        i = 1;
        format = (const uint8_t *)formatString;
        formatEnd = format + formatLength;
        while (format < formatEnd) {
            for (p = format; format < formatEnd && *format != '%'; format++)
                continue;
            dynamicBufferPut(&dynamicBuffer, p, format - p);
            if (format >= formatEnd)
                break;
            q = fmtbuf;
            *q++ = *format++;  /* copy '%' */

            /* flags */
            for(;;) {
                c = *format;
                if (c == '0' || c == '#' || c == '+' || c == '-' || c == ' ' ||
                    c == '\'') {
                    if (q >= fmtbuf + sizeof(fmtbuf) - 1)
                        goto invalid;
                    *q++ = c;
                    format++;
                } else {
                    break;
                }
            }
            /* width */
            if (*format == '*') {
                if (i >= argumentCount)
                    goto missing;
                if (context->ToInt32(&int32Argument, argumentValues[i++]))
                    goto fail;
                q += snprintf(q, fmtbuf + sizeof(fmtbuf) - q, "%d", int32Argument);
                format++;
            } else {
                while (myIsdigit(*format)) {
                    if (q >= fmtbuf + sizeof(fmtbuf) - 1)
                        goto invalid;
                    *q++ = *format++;
                }
            }
            if (*format == '.') {
                if (q >= fmtbuf + sizeof(fmtbuf) - 1)
                    goto invalid;
                *q++ = *format++;
                if (*format == '*') {
                    if (i >= argumentCount)
                        goto missing;
                    if (context->ToInt32(&int32Argument, argumentValues[i++]))
                        goto fail;
                    q += snprintf(q, fmtbuf + sizeof(fmtbuf) - q, "%d", int32Argument);
                    format++;
                } else {
                    while (myIsdigit(*format)) {
                        if (q >= fmtbuf + sizeof(fmtbuf) - 1)
                            goto invalid;
                        *q++ = *format++;
                    }
                }
            }

            /* we only support the "l" modifier for 64 bit numbers */
            mod = ' ';
            if (*format == 'l') {
                mod = *format++;
            }

            /* type */
            c = *format++;
            if (q >= fmtbuf + sizeof(fmtbuf) - 1)
                goto invalid;
            *q++ = c;
            *q = '\0';

            switch (c) {
            case 'c':
                if (i >= argumentCount)
                    goto missing;
                if (JS_IsString(argumentValues[i])) {
                    stringArgument = context->ToCString(argumentValues[i++]);
                    if (!stringArgument)
                        goto fail;
                    int32Argument = unicodeFromUtf8((const uint8_t *)stringArgument, UTF8_CHAR_LEN_MAX, &p);
                    context->FreeCString(stringArgument);
                } else {
                    if (context->ToInt32(&int32Argument, argumentValues[i++]))
                        goto fail;
                }
                /* handle utf-8 encoding explicitly */
                if ((unsigned)int32Argument > 0x10FFFF)
                    int32Argument = 0xFFFD;
                /* ignore conversion flags, width and precision */
                length = unicodeToUtf8(cbuf, int32Argument);
                dynamicBufferPut(&dynamicBuffer, cbuf, length);
                break;

            case 'd':
            case 'i':
            case 'o':
            case 'u':
            case 'x':
            case 'X':
                if (i >= argumentCount)
                    goto missing;
                if (context->ToInt64Ext(&int64Argument, argumentValues[i++]))
                    goto fail;
                if (mod == 'l') {
                    /* 64 bit number */
#if defined(_WIN32)
                    if (q >= fmtbuf + sizeof(fmtbuf) - 3)
                        goto invalid;
                    q[2] = q[-1];
                    q[-1] = 'I';
                    q[0] = '6';
                    q[1] = '4';
                    q[3] = '\0';
                    dynamicBufferPrintfFun(&dynamicBuffer, fmtbuf, (int64_t)int64Argument);
#else
                    if (q >= fmtbuf + sizeof(fmtbuf) - 2)
                        goto invalid;
                    q[1] = q[-1];
                    q[-1] = q[0] = 'l';
                    q[2] = '\0';
                    dynamicBufferPrintfFun(&dynamicBuffer, fmtbuf, (long long)int64Argument);
#endif
                } else {
                    dynamicBufferPrintfFun(&dynamicBuffer, fmtbuf, (int)int64Argument);
                }
                break;

            case 's':
                if (i >= argumentCount)
                    goto missing;
                /* XXX: handle strings containing null characters */
                stringArgument = context->ToCString(argumentValues[i++]);
                if (!stringArgument)
                    goto fail;
                dynamicBufferPrintfFun(&dynamicBuffer, fmtbuf, stringArgument);
                context->FreeCString(stringArgument);
                break;

            case 'e':
            case 'f':
            case 'g':
            case 'a':
            case 'E':
            case 'F':
            case 'G':
            case 'A':
                if (i >= argumentCount)
                    goto missing;
                if (context->ToFloat64(&doubleArgument, argumentValues[i++]))
                    goto fail;
                dynamicBufferPrintfFun(&dynamicBuffer, fmtbuf, doubleArgument);
                break;

            case '%':
                dynamicBufferPutc(&dynamicBuffer, '%');
                break;

            default:
                /* XXX: should support an extension mechanism */
            invalid:
                context->ThrowTypeError("invalid conversion specifier in format string");
                goto fail;
            missing:
                context->ThrowReferenceError("missing argument for conversion specifier");
                goto fail;
            }
        }
        context->FreeCString(formatString);
    }
    if (dynamicBuffer.error) {
        result = context->ThrowOutOfMemory();
    } else {
        if (fp) {
            length = fwrite(dynamicBuffer.buffer, 1, dynamicBuffer.size, fp);
            result = context->NewInt32(length);
        } else {
            result = context->NewStringLen((char *)dynamicBuffer.buffer, dynamicBuffer.size);
        }
    }
    dynamicBufferFree(&dynamicBuffer);
    return result;

fail:
    context->FreeCString(formatString);
    dynamicBufferFree(&dynamicBuffer);
    return JS_EXCEPTION;
}

uint8_t *jsLoadFile(JSContext *context, size_t *pbufLength, const char *filename)
{
    FILE *f;
    uint8_t *buffer;
    size_t bufferLength;
    long lret;

    f = fopen(filename, "rb");
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) < 0)
        goto fail;
    lret = ftell(f);
    if (lret < 0)
        goto fail;
    /* XXX: on Linux, ftell() return LONG_MAX for directories */
    if (lret == LONG_MAX) {
        errno = EISDIR;
        goto fail;
    }
    bufferLength = lret;
    if (fseek(f, 0, SEEK_SET) < 0)
        goto fail;
    if (context)
        buffer = (uint8_t*)jsMalloc(context, bufferLength + 1);
    else
        buffer = (uint8_t*)malloc(bufferLength + 1);
    if (!buffer)
        goto fail;
    if (fread(buffer, 1, bufferLength, f) != bufferLength) {
        errno = EIO;
        if (context)
            jsFree(context, buffer);
        else
            free(buffer);
    fail:
        fclose(f);
        return NULL;
    }
    buffer[bufferLength] = '\0';
    fclose(f);
    if (pbufLength) *pbufLength = bufferLength;
    return buffer;
}

/* load and evaluate a file */
static JSValue js_loadScript(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    uint8_t *buffer;
    const char *filename;
    JSValue returnValue;
    size_t bufferLength;

    filename = context->ToCString(argumentValues[0]);
    if (!filename)
        return JS_EXCEPTION;
    buffer = jsLoadFile(context, &bufferLength, filename);
    if (!buffer) {
        context->ThrowReferenceError("could not load '%s'", filename);
        context->FreeCString(filename);
        return JS_EXCEPTION;
    }
    returnValue = context->Eval((char *)buffer, bufferLength, filename,
                  JS_EVAL_TYPE_GLOBAL);
    jsFree(context, buffer);
    context->FreeCString(filename);
    return returnValue;
}

/* load a file as a UTF-8 encoded string */
static JSValue js_std_loadFile(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues)
{
    uint8_t *buffer;
    const char *filename;
    JSValue returnValue;
    size_t bufferLength;

    filename = context->ToCString(argumentValues[0]);
    if (!filename)
        return JS_EXCEPTION;
    buffer = jsLoadFile(context, &bufferLength, filename);
    context->FreeCString(filename);
    if (!buffer)
        return JS_NULL;
    returnValue = context->NewStringLen((char *)buffer, bufferLength);
    jsFree(context, buffer);
    return returnValue;
}

typedef JSModuleDef *(JSInitModuleFunc)(JSContext *context,
                                        const char *module_name);


#if defined(_WIN32)
static JSModuleDef *jsModuleLoaderSo(JSContext *context,
                                        const char *module_name)
{
    context->ThrowReferenceError("shared library modules are not supported yet");
    return NULL;
}
#else
static JSModuleDef *jsModuleLoaderSo(JSContext *context,
                                        const char *module_name)
{
    JSModuleDef *m;
    void *hd;
    JSInitModuleFunc *initialize;
    char *filename;

    if (!strchr(module_name, '/')) {
        /* must add a '/' so that the DLL is not searched in the
           system library paths */
        filename = jsMalloc(context, strlen(module_name) + 2 + 1);
        if (!filename)
            return NULL;
        strcpy(filename, "./");
        strcpy(filename + 2, module_name);
    } else {
        filename = (char *)module_name;
    }

    /* C module */
    hd = dlopen(filename, RTLD_NOW | RTLD_LOCAL);
    if (filename != module_name)
        jsFree(context, filename);
    if (!hd) {
        context->ThrowReferenceError("could not load module filename '%s' as shared library",
                               module_name);
        goto fail;
    }

    initialize = dlsym(hd, "js_init_module");
    if (!initialize) {
        context->ThrowReferenceError("could not load module filename '%s': js_init_module not found",
                               module_name);
        goto fail;
    }

    m = initialize(context, module_name);
    if (!m) {
        context->ThrowReferenceError("could not load module filename '%s': initialization error",
                               module_name);
    fail:
        if (hd)
            dlclose(hd);
        return NULL;
    }
    return m;
}
#endif /* !_WIN32 */

int jsModuleSetImportMeta(JSContext *context, JSValueConst functionValue,
                              JS_BOOL useRealpath, JS_BOOL isMain)
{
    JSModuleDef *m;
    char buffer[PATH_MAX + 16];
    JSValue metaObject;
    JSAtom moduleNameAtom;
    const char *module_name;

    assert(functionValue.tag() == JS_TAG_MODULE);
    m = (JSModuleDef *)functionValue.asPointer();

    moduleNameAtom = context->GetModuleName(m);
    module_name = context->AtomToCString(moduleNameAtom);
    context->FreeAtom(moduleNameAtom);
    if (!module_name)
        return -1;
    if (!strchr(module_name, ':')) {
        strcpy(buffer, "file://");
#if !defined(_WIN32)
        /* realpath() cannot be used with modules compiled with qjsc
           because the corresponding module source code is not
           necessarily present */
        if (useRealpath) {
            char *result = realpath(module_name, buffer + strlen(buffer));
            if (!result) {
                context->ThrowTypeError("realpath failure");
                context->FreeCString(module_name);
                return -1;
            }
        } else
#endif
        {
            pstrcat(buffer, sizeof(buffer), module_name);
        }
    } else {
        pstrcpy(buffer, sizeof(buffer), module_name);
    }
    context->FreeCString(module_name);

    metaObject = context->GetImportMeta(m);
    if (JS_IsException(metaObject))
        return -1;
    context->DefinePropertyValueStr(metaObject, CSTR("url"),
                              context->NewString(CString::FromArray(buffer)),
                              JS_PROP_C_W_E);
    context->DefinePropertyValueStr(metaObject, CSTR("main"),
                              context->NewBool(isMain),
                              JS_PROP_C_W_E);
    context->FreeValue(metaObject);
    return 0;
}

static int jsonModuleInitialize(JSContext *context, JSModuleDef *m)
{
    JSValue value;
    value = context->GetModulePrivateValue(m);
    context->SetModuleExport(m, CSTR("default"), value);
    return 0;
}

static JSModuleDef *createDataModule(JSContext *context, const char *module_name, JSValue value)
{
    JSModuleDef *m;
    m = context->NewCModule(CString::FromNul(module_name, CSTRING_MAX_LEN), jsonModuleInitialize);
    if (!m) {
        context->FreeValue(value);
        return NULL;
    }
    /* only export the "default" symbol which will contain the JSON object */
    context->AddModuleExport(m, CSTR("default"));
    context->SetModulePrivateValue(m, value);
    return m;
}

/* in order to conform with the specification, only the keys should be
   tested and not the associated values. */
int jsModuleCheckAttributes(JSContext *context, void *opaque,
                               JSValueConst attributes)
{
    JSPropertyEnum *tab;
    uint32_t i, length;
    int returnValue;
    const char *cstr;
    size_t cStringLength;
    
    if (context->GetOwnPropertyNames(&tab, &length, attributes, JS_GPN_ENUM_ONLY | JS_GPN_STRING_MASK))
        return -1;
    returnValue = 0;
    for(i = 0; i < length; i++) {
        cstr = context->AtomToCStringLen(&cStringLength, tab[i].atom);
        if (!cstr) {
            returnValue = -1;
            break;
        }
        if (!(cStringLength == 4 && !memcmp(cstr, "type", cStringLength))) {
            context->ThrowTypeError("import attribute '%s' is not supported", cstr);
            returnValue = -1;
        }
        context->FreeCString(cstr);
        if (returnValue)
            break;
    }
    context->FreePropertyEnum(tab, length);
    return returnValue;
}

/* return the module type according to 'attributes' or -1 if error */
int jsModuleImportType(JSContext *context, JSValueConst attributes)
{
    JSValue str;
    const char *cstr;
    size_t length;
    BOOL result;

    if (JS_IsUndefined(attributes))
        return JS_IMPORT_TYPE_JS;
    str = context->GetPropertyStr(attributes, CSTR("type"));
    if (JS_IsException(str))
        return -1;
    if (!JS_IsString(str))
        return JS_IMPORT_TYPE_JS;
    cstr = context->ToCStringLen(&length, str);
    context->FreeValue(str);
    if (!cstr)
        return -1;
    /* XXX: raise an error if unknown type ? */
    if (length == 4 && !memcmp(cstr, "json", length)) {
        result = JS_IMPORT_TYPE_JSON;
    } else if (length == 5 && !memcmp(cstr, "json5", length)) {
        result = JS_IMPORT_TYPE_JSON5;
    } else if (length == 4 && !memcmp(cstr, "text", length)) {
        result = JS_IMPORT_TYPE_TEXT;
    } else if (length == 5 && !memcmp(cstr, "bytes", length)) {
        result = JS_IMPORT_TYPE_BYTES;
    } else {
        /* unknown type - throw error */
        context->ThrowTypeError("unsupported module type: '%s'", cstr);
        result = -1;
    }
    context->FreeCString(cstr);
    return result;
}

JSModuleDef *jsModuleLoader(JSContext *context,
                              const char *module_name, void *opaque,
                              JSValueConst attributes)
{
    JSModuleDef *m;
    
    if (hasSuffix(module_name, ".so")) {
        m = jsModuleLoaderSo(context, module_name);
    } else {
        size_t bufferLength;
        uint8_t *buffer;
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

        /* the .json suffix only selects the JSON type when no type attribute
           was given, so that e.g. 'with { type: "text" }' is honored */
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
            jsModuleSetImportMeta(context, value, TRUE, FALSE);
            /* the module is already referenced, so we must free it */
            m = (JSModuleDef *)value.asPointer();
            context->FreeValue(value);
        } else {
            m = createDataModule(context, module_name, value);
            if (!m)
                return NULL;
        }
    }
    return m;
}

static JSValue jsStdExit(JSContext *context, JSValueConst thisValue,
                           int argumentCount, JSValueConst *argumentValues)
{
    int status;
    if (context->ToInt32(&status, argumentValues[0]))
        status = -1;
    exit(status);
    return JS_UNDEFINED;
}

static JSValue jsStdGetenv(JSContext *context, JSValueConst thisValue,
                           int argumentCount, JSValueConst *argumentValues)
{
    const char *name, *str;
    name = context->ToCString(argumentValues[0]);
    if (!name)
        return JS_EXCEPTION;
    str = getenv(name);
    context->FreeCString(name);
    if (!str)
        return JS_UNDEFINED;
    else
        return context->NewString(CString::FromNul(str, CSTRING_MAX_LEN));
}

#if defined(_WIN32)
static void setenv(const char *name, const char *value, int overwrite)
{
    char *str;
    size_t name_len, valueLength;
    name_len = strlen(name);
    valueLength = strlen(value);
    str = (char*)malloc(name_len + 1 + valueLength + 1);
    memcpy(str, name, name_len);
    str[name_len] = '=';
    memcpy(str + name_len + 1, value, valueLength);
    str[name_len + 1 + valueLength] = '\0';
    _putenv(str);
    free(str);
}

static void unsetenv(const char *name)
{
    setenv(name, "", TRUE);
}
#endif /* _WIN32 */

static JSValue jsStdSetenv(JSContext *context, JSValueConst thisValue,
                           int argumentCount, JSValueConst *argumentValues)
{
    const char *name, *value;
    name = context->ToCString(argumentValues[0]);
    if (!name)
        return JS_EXCEPTION;
    value = context->ToCString(argumentValues[1]);
    if (!value) {
        context->FreeCString(name);
        return JS_EXCEPTION;
    }
    setenv(name, value, TRUE);
    context->FreeCString(name);
    context->FreeCString(value);
    return JS_UNDEFINED;
}

static JSValue jsStdUnsetenv(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues)
{
    const char *name;
    name = context->ToCString(argumentValues[0]);
    if (!name)
        return JS_EXCEPTION;
    unsetenv(name);
    context->FreeCString(name);
    return JS_UNDEFINED;
}

/* return an object containing the list of the available environment
   variables. */
static JSValue jsStdGetenviron(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    char **envp;
    const char *name, *p, *value;
    JSValue object;
    uint32_t index;
    size_t name_len;
    JSAtom atom;
    int returnValue;

    object = context->NewObject();
    if (JS_IsException(object))
        return JS_EXCEPTION;
    envp = environ;
    for(index = 0; envp[index] != NULL; index++) {
        name = envp[index];
        p = strchr(name, '=');
        name_len = p - name;
        if (!p)
            continue;
        value = p + 1;
        atom = context->NewAtomLen(name, name_len);
        if (atom == JS_ATOM_NULL)
            goto fail;
        returnValue = context->DefinePropertyValue(object, atom, context->NewString(CString::FromNul(value, CSTRING_MAX_LEN)),
                                     JS_PROP_C_W_E);
        context->FreeAtom(atom);
        if (returnValue < 0)
            goto fail;
    }
    return object;
 fail:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue jsStdGc(JSContext *context, JSValueConst thisValue,
                         int argumentCount, JSValueConst *argumentValues)
{
    context->GetRuntime()->RunGC();
    return JS_UNDEFINED;
}

static int interruptHandler(JSRuntime *runtime, void *opaque)
{
    return (osPendingSignals >> SIGINT) & 1;
}

static int getBoolOption(JSContext *context, BOOL *pbool,
                           JSValueConst object,
                           const char *option)
{
    JSValue value;
    value = context->GetPropertyStr(object, CString::FromNul(option, CSTRING_MAX_LEN));
    if (JS_IsException(value))
        return -1;
    if (!JS_IsUndefined(value)) {
        *pbool = context->ToBool(value);
    }
    context->FreeValue(value);
    return 0;
}

static JSValue js_evalScript(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    JSRuntime *runtime = context->GetRuntime();
    JSThreadState *ts = (JSThreadState*)runtime->GetRuntimeOpaque();
    const char *str;
    size_t length;
    JSValue returnValue;
    JSValueConst optionsObject;
    BOOL backtraceBarrier = FALSE;
    BOOL isAsync = FALSE;
    int flags;

    if (argumentCount >= 2) {
        optionsObject = argumentValues[1];
        if (getBoolOption(context, &backtraceBarrier, optionsObject,
                            "backtrace_barrier"))
            return JS_EXCEPTION;
        if (getBoolOption(context, &isAsync, optionsObject,
                            "async"))
            return JS_EXCEPTION;
    }

    str = context->ToCStringLen(&length, argumentValues[0]);
    if (!str)
        return JS_EXCEPTION;
    if (!ts->recvPipe && ++ts->evalScriptRecurse == 1) {
        /* install the interrupt handler */
        context->GetRuntime()->SetInterruptHandler(interruptHandler, NULL);
    }
    flags = JS_EVAL_TYPE_GLOBAL;
    if (backtraceBarrier)
        flags |= JS_EVAL_FLAG_BACKTRACE_BARRIER;
    if (isAsync)
        flags |= JS_EVAL_FLAG_ASYNC;
    returnValue = context->Eval(str, length, "<evalScript>", flags);
    context->FreeCString(str);
    if (!ts->recvPipe && --ts->evalScriptRecurse == 0) {
        /* remove the interrupt handler */
        context->GetRuntime()->SetInterruptHandler(NULL, NULL);
        osPendingSignals &= ~((uint64_t)1 << SIGINT);
        /* convert the uncatchable "interrupted" error into a normal error
           so that it can be caught by the REPL */
        if (JS_IsException(returnValue))
            context->SetUncatchableException(FALSE);
    }
    return returnValue;
}

static JSClassID jsStdFileClassId;

typedef struct {
    FILE *f;
    BOOL closeInFinalizer;
    BOOL isPopen;
} JSSTDFile;

static void jsStdFileFinalizer(JSRuntime *runtime, JSValue value)
{
    JSSTDFile *s = (JSSTDFile*)JS_GetOpaque(value, jsStdFileClassId);
    if (s) {
        if (s->f && s->closeInFinalizer) {
            if (s->isPopen)
                pclose(s->f);
            else
                fclose(s->f);
        }
        runtime->Free(s);
    }
}

static ssize_t jsGetErrno(ssize_t returnValue)
{
    if (returnValue == -1)
        returnValue = -errno;
    return returnValue;
}

static JSValue jsStdStrerror(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    int error;
    if (context->ToInt32(&error, argumentValues[0]))
        return JS_EXCEPTION;
    return context->NewString(CString::FromNul(strerror(error), CSTRING_MAX_LEN));
}

static JSValue js_std_parseExtJSON(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    JSValue object;
    const char *str;
    size_t length;

    str = context->ToCStringLen(&length, argumentValues[0]);
    if (!str)
        return JS_EXCEPTION;
    object = context->ParseJSON2(str, length, "<input>", JS_PARSE_JSON_EXT);
    context->FreeCString(str);
    return object;
}

static JSValue jsNewStdFile(JSContext *context, FILE *f,
                               BOOL closeInFinalizer,
                               BOOL isPopen)
{
    JSSTDFile *s;
    JSValue object;
    object = context->NewObjectClass(jsStdFileClassId);
    if (JS_IsException(object))
        return object;
    s = (JSSTDFile*)jsMallocz(context, sizeof(*s));
    if (!s) {
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    s->closeInFinalizer = closeInFinalizer;
    s->isPopen = isPopen;
    s->f = f;
    JS_SetOpaque(object, s);
    return object;
}

static void jsSetErrorObject(JSContext *context, JSValue object, int error)
{
    if (!JS_IsUndefined(object)) {
        context->SetPropertyStr(object, CSTR("errno"), context->NewInt32(error));
    }
}

static JSValue jsStdOpen(JSContext *context, JSValueConst thisValue,
                           int argumentCount, JSValueConst *argumentValues)
{
    const char *filename, *mode = NULL;
    FILE *f;
    int error;

    filename = context->ToCString(argumentValues[0]);
    if (!filename)
        goto fail;
    mode = context->ToCString(argumentValues[1]);
    if (!mode)
        goto fail;
    if (mode[strspn(mode, "rwa+b")] != '\0') {
        context->ThrowTypeError("invalid file mode");
        goto fail;
    }

    f = fopen(filename, mode);
    if (!f)
        error = errno;
    else
        error = 0;
    if (argumentCount >= 3)
        jsSetErrorObject(context, argumentValues[2], error);
    context->FreeCString(filename);
    context->FreeCString(mode);
    if (!f)
        return JS_NULL;
    return jsNewStdFile(context, f, TRUE, FALSE);
 fail:
    context->FreeCString(filename);
    context->FreeCString(mode);
    return JS_EXCEPTION;
}

static JSValue jsStdPopen(JSContext *context, JSValueConst thisValue,
                            int argumentCount, JSValueConst *argumentValues)
{
    const char *filename, *mode = NULL;
    FILE *f;
    int error;

    filename = context->ToCString(argumentValues[0]);
    if (!filename)
        goto fail;
    mode = context->ToCString(argumentValues[1]);
    if (!mode)
        goto fail;
    if (mode[strspn(mode, "rw")] != '\0') {
        context->ThrowTypeError("invalid file mode");
        goto fail;
    }

    f = popen(filename, mode);
    if (!f)
        error = errno;
    else
        error = 0;
    if (argumentCount >= 3)
        jsSetErrorObject(context, argumentValues[2], error);
    context->FreeCString(filename);
    context->FreeCString(mode);
    if (!f)
        return JS_NULL;
    return jsNewStdFile(context, f, TRUE, TRUE);
 fail:
    context->FreeCString(filename);
    context->FreeCString(mode);
    return JS_EXCEPTION;
}

static JSValue jsStdFdopen(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    const char *mode;
    FILE *f;
    int functionDefinition, error;

    if (context->ToInt32(&functionDefinition, argumentValues[0]))
        return JS_EXCEPTION;
    mode = context->ToCString(argumentValues[1]);
    if (!mode)
        goto fail;
    if (mode[strspn(mode, "rwa+")] != '\0') {
        context->ThrowTypeError("invalid file mode");
        goto fail;
    }

    f = fdopen(functionDefinition, mode);
    if (!f)
        error = errno;
    else
        error = 0;
    if (argumentCount >= 3)
        jsSetErrorObject(context, argumentValues[2], error);
    context->FreeCString(mode);
    if (!f)
        return JS_NULL;
    return jsNewStdFile(context, f, TRUE, FALSE);
 fail:
    context->FreeCString(mode);
    return JS_EXCEPTION;
}

static JSValue jsStdTmpfile(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues)
{
    FILE *f;
    f = tmpfile();
    if (argumentCount >= 1)
        jsSetErrorObject(context, argumentValues[0], f ? 0 : errno);
    if (!f)
        return JS_NULL;
    return jsNewStdFile(context, f, TRUE, FALSE);
}

static JSValue jsStdSprintf(JSContext *context, JSValueConst thisValue,
                          int argumentCount, JSValueConst *argumentValues)
{
    return jsPrintfInternal(context, argumentCount, argumentValues, NULL);
}

static JSValue jsStdPrintf(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    return jsPrintfInternal(context, argumentCount, argumentValues, stdout);
}

static FILE *jsStdFileGet(JSContext *context, JSValueConst object)
{
    JSSTDFile *s = (JSSTDFile*)context->GetOpaque2(object, jsStdFileClassId);
    if (!s)
        return NULL;
    if (!s->f) {
        context->ThrowTypeError("invalid file handle");
        return NULL;
    }
    return s->f;
}

static JSValue jsStdFilePuts(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues, int magic)
{
    FILE *f;
    int i;
    const char *str;
    size_t length;

    if (magic == 0) {
        f = stdout;
    } else {
        f = jsStdFileGet(context, thisValue);
        if (!f)
            return JS_EXCEPTION;
    }

    for(i = 0; i < argumentCount; i++) {
        str = context->ToCStringLen(&length, argumentValues[i]);
        if (!str)
            return JS_EXCEPTION;
        fwrite(str, 1, length, f);
        context->FreeCString(str);
    }
    return JS_UNDEFINED;
}

static JSValue jsStdFileClose(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    JSSTDFile *s = (JSSTDFile*)context->GetOpaque2(thisValue, jsStdFileClassId);
    int error;
    if (!s)
        return JS_EXCEPTION;
    if (!s->f)
        return context->ThrowTypeError("invalid file handle");
    if (s->isPopen)
        error = jsGetErrno(pclose(s->f));
    else
        error = jsGetErrno(fclose(s->f));
    s->f = NULL;
    return context->NewInt32(error);
}

static JSValue jsStdFilePrintf(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    FILE *f = jsStdFileGet(context, thisValue);
    if (!f)
        return JS_EXCEPTION;
    return jsPrintfInternal(context, argumentCount, argumentValues, f);
}

static void jsPrintValueWrite(void *opaque, const char *buffer, size_t length)
{
    FILE *fo = (FILE*)opaque;
    fwrite(buffer, 1, length, fo);
}

static JSValue js_std_file_printObject(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    context->PrintValue(jsPrintValueWrite, stdout, argumentValues[0], NULL);
    return JS_UNDEFINED;
}

/* for testing only */

static void jsSprintValueWrite(void *opaque, const char *buffer, size_t length)
{
    DynBuf *dynamicBuffer = (DynBuf*)opaque;
    dynamicBufferPut(dynamicBuffer, (const uint8_t *)buffer, length);
}

static JSValue js_std_file_sprintObject(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    DynBuf dynamicBuffer;
    JSValue result;

    dynamicBufferInit2(&dynamicBuffer, context->GetRuntime(), (DynBufReallocFunc *)jsReallocateRuntime);
    context->PrintValue(jsSprintValueWrite, &dynamicBuffer, argumentValues[0], NULL);
    if (dynamicBufferError(&dynamicBuffer)) {
        result = context->ThrowOutOfMemory();
    } else {
        result = context->NewStringLen((const char *)dynamicBuffer.buffer, dynamicBuffer.size);
    }
    dynamicBufferFree(&dynamicBuffer);
    return result;
}

static JSValue jsStdFileFlush(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    FILE *f = jsStdFileGet(context, thisValue);
    if (!f)
        return JS_EXCEPTION;
    fflush(f);
    return JS_UNDEFINED;
}

static JSValue jsStdFileTell(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues, int isBigint)
{
    FILE *f = jsStdFileGet(context, thisValue);
    int64_t position;
    if (!f)
        return JS_EXCEPTION;
#if defined(__linux__) || defined(__GLIBC__)
    position = ftello(f);
#else
    position = ftell(f);
#endif
    if (isBigint)
        return context->NewBigInt64(position);
    else
        return context->NewInt64(position);
}

static JSValue jsStdFileSeek(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    FILE *f = jsStdFileGet(context, thisValue);
    int64_t position;
    int whence, returnValue;
    if (!f)
        return JS_EXCEPTION;
    if (context->ToInt64Ext(&position, argumentValues[0]))
        return JS_EXCEPTION;
    if (context->ToInt32(&whence, argumentValues[1]))
        return JS_EXCEPTION;
#if defined(__linux__) || defined(__GLIBC__)
    returnValue = fseeko(f, position, whence);
#else
    returnValue = fseek(f, position, whence);
#endif
    if (returnValue < 0)
        returnValue = -errno;
    return context->NewInt32(returnValue);
}

static JSValue jsStdFileEof(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues)
{
    FILE *f = jsStdFileGet(context, thisValue);
    if (!f)
        return JS_EXCEPTION;
    return context->NewBool(feof(f));
}

static JSValue jsStdFileError(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues)
{
    FILE *f = jsStdFileGet(context, thisValue);
    if (!f)
        return JS_EXCEPTION;
    return context->NewBool(ferror(f));
}

static JSValue jsStdFileClearerr(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues)
{
    FILE *f = jsStdFileGet(context, thisValue);
    if (!f)
        return JS_EXCEPTION;
    clearerr(f);
    return JS_UNDEFINED;
}

static JSValue jsStdFileFileno(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    FILE *f = jsStdFileGet(context, thisValue);
    if (!f)
        return JS_EXCEPTION;
    return context->NewInt32(fileno(f));
}

static JSValue jsStdFileReadWrite(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues, int magic)
{
    FILE *f = jsStdFileGet(context, thisValue);
    uint64_t position, length;
    size_t size, returnValue;
    uint8_t *buffer;

    if (!f)
        return JS_EXCEPTION;
    if (context->ToIndex(&position, argumentValues[1]))
        return JS_EXCEPTION;
    if (context->ToIndex(&length, argumentValues[2]))
        return JS_EXCEPTION;
    buffer = context->GetArrayBuffer(&size, argumentValues[0]);
    if (!buffer)
        return JS_EXCEPTION;
    if (position + length > size)
        return context->ThrowRangeError("read/write array buffer overflow");
    if (magic)
        returnValue = fwrite(buffer + position, 1, length, f);
    else
        returnValue = fread(buffer + position, 1, length, f);
    return context->NewInt64(returnValue);
}

/* XXX: could use less memory and go faster */
static JSValue jsStdFileGetline(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    FILE *f = jsStdFileGet(context, thisValue);
    int c;
    DynBuf dynamicBuffer;
    JSValue object;

    if (!f)
        return JS_EXCEPTION;

    jsStdDynamicBufferInitialize(context, &dynamicBuffer);
    for(;;) {
        c = fgetc(f);
        if (c == EOF) {
            if (dynamicBuffer.size == 0) {
                /* EOF */
                dynamicBufferFree(&dynamicBuffer);
                return JS_NULL;
            } else {
                break;
            }
        }
        if (c == '\n')
            break;
        if (dynamicBufferPutc(&dynamicBuffer, c)) {
            dynamicBufferFree(&dynamicBuffer);
            return context->ThrowOutOfMemory();
        }
    }
    object = context->NewStringLen((const char *)dynamicBuffer.buffer, dynamicBuffer.size);
    dynamicBufferFree(&dynamicBuffer);
    return object;
}

/* XXX: could use less memory and go faster */
static JSValue js_std_file_readAsString(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues)
{
    FILE *f = jsStdFileGet(context, thisValue);
    int c;
    DynBuf dynamicBuffer;
    JSValue object;
    uint64_t maximumSize64;
    size_t max_size;
    JSValueConst maximumSizeValue;

    if (!f)
        return JS_EXCEPTION;

    if (argumentCount >= 1)
        maximumSizeValue = argumentValues[0];
    else
        maximumSizeValue = JS_UNDEFINED;
    max_size = (size_t)-1;
    if (!JS_IsUndefined(maximumSizeValue)) {
        if (context->ToIndex(&maximumSize64, maximumSizeValue))
            return JS_EXCEPTION;
        if (maximumSize64 < max_size)
            max_size = maximumSize64;
    }

    jsStdDynamicBufferInitialize(context, &dynamicBuffer);
    while (max_size != 0) {
        c = fgetc(f);
        if (c == EOF)
            break;
        if (dynamicBufferPutc(&dynamicBuffer, c)) {
            dynamicBufferFree(&dynamicBuffer);
            return JS_EXCEPTION;
        }
        max_size--;
    }
    object = context->NewStringLen((const char *)dynamicBuffer.buffer, dynamicBuffer.size);
    dynamicBufferFree(&dynamicBuffer);
    return object;
}

static JSValue js_std_file_getByte(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    FILE *f = jsStdFileGet(context, thisValue);
    if (!f)
        return JS_EXCEPTION;
    return context->NewInt32(fgetc(f));
}

static JSValue js_std_file_putByte(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    FILE *f = jsStdFileGet(context, thisValue);
    int c;
    if (!f)
        return JS_EXCEPTION;
    if (context->ToInt32(&c, argumentValues[0]))
        return JS_EXCEPTION;
    c = fputc(c, f);
    return context->NewInt32(c);
}

/* urlGet */

#define URL_GET_PROGRAM "curl -s -i --"
#define URL_GET_BUF_SIZE 4096

static int httpGetHeaderLine(FILE *f, char *buffer, size_t buf_size,
                                DynBuf *dynamicBuffer)
{
    int c;
    char *p;

    p = buffer;
    for(;;) {
        c = fgetc(f);
        if (c < 0)
            return -1;
        if ((p - buffer) < buf_size - 1)
            *p++ = c;
        if (dynamicBuffer)
            dynamicBufferPutc(dynamicBuffer, c);
        if (c == '\n')
            break;
    }
    *p = '\0';
    return 0;
}

static int httpGetStatus(const char *buffer)
{
    const char *p = buffer;
    while (*p != ' ' && *p != '\0')
        p++;
    if (*p != ' ')
        return 0;
    while (*p == ' ')
        p++;
    return atoi(p);
}

static JSValue js_std_urlGet(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    const char *url;
    DynBuf cmdBuffer;
    DynBuf dataBufferS, *dataBuffer = &dataBufferS;
    DynBuf headerBufferS, *headerBuffer = &headerBufferS;
    char *buffer;
    size_t i, length;
    int status;
    JSValue response = JS_UNDEFINED, returnValueObject;
    JSValueConst optionsObject;
    FILE *f;
    BOOL binaryFlag, fullFlag;

    url = context->ToCString(argumentValues[0]);
    if (!url)
        return JS_EXCEPTION;

    binaryFlag = FALSE;
    fullFlag = FALSE;

    if (argumentCount >= 2) {
        optionsObject = argumentValues[1];

        if (getBoolOption(context, &binaryFlag, optionsObject, "binary"))
            goto failObject;

        if (getBoolOption(context, &fullFlag, optionsObject, "full")) {
        failObject:
            context->FreeCString(url);
            return JS_EXCEPTION;
        }
    }

    jsStdDynamicBufferInitialize(context, &cmdBuffer);
    dynamicBufferPrintf(&cmdBuffer, "%s '", URL_GET_PROGRAM);
    for(i = 0; url[i] != '\0'; i++) {
        unsigned char c = url[i];
        switch (c) {
        case '\'':
            /* shell single quoted string does not support \' */
            dynamicBufferPutstr(&cmdBuffer, "'\\''");
            break;
        case '[': case ']': case '{': case '}': case '\\':
            /* prevent interpretation by curl as range or set specification */
            dynamicBufferPutc(&cmdBuffer, '\\');
            /* FALLTHROUGH */
        default:
            dynamicBufferPutc(&cmdBuffer, c);
            break;
        }
    }
    context->FreeCString(url);
    dynamicBufferPutstr(&cmdBuffer, "'");
    dynamicBufferPutc(&cmdBuffer, '\0');
    if (dynamicBufferError(&cmdBuffer)) {
        dynamicBufferFree(&cmdBuffer);
        return JS_EXCEPTION;
    }
    //    printf("%s\n", (char *)cmd_buf.buf);
    f = popen((char *)cmdBuffer.buffer, "r");
    dynamicBufferFree(&cmdBuffer);
    if (!f) {
        return context->ThrowTypeError("could not start curl");
    }

    jsStdDynamicBufferInitialize(context, dataBuffer);
    jsStdDynamicBufferInitialize(context, headerBuffer);

    buffer = (char*)jsMalloc(context, URL_GET_BUF_SIZE);
    if (!buffer)
        goto fail;

    /* get the HTTP status */
    if (httpGetHeaderLine(f, buffer, URL_GET_BUF_SIZE, NULL) < 0) {
        status = 0;
        goto badHeader;
    }
    status = httpGetStatus(buffer);
    if (!fullFlag && !(status >= 200 && status <= 299)) {
        goto badHeader;
    }

    /* wait until there is an empty line */
    for(;;) {
        if (httpGetHeaderLine(f, buffer, URL_GET_BUF_SIZE, headerBuffer) < 0) {
        badHeader:
            response = JS_NULL;
            goto done;
        }
        if (!strcmp(buffer, "\r\n"))
            break;
    }
    if (dynamicBufferError(headerBuffer))
        goto fail;
    headerBuffer->size -= 2; /* remove the trailing CRLF */

    /* download the data */
    for(;;) {
        length = fread(buffer, 1, URL_GET_BUF_SIZE, f);
        if (length == 0)
            break;
        dynamicBufferPut(dataBuffer, (uint8_t *)buffer, length);
    }
    if (dynamicBufferError(dataBuffer))
        goto fail;
    if (binaryFlag) {
        response = context->NewArrayBufferCopy(dataBuffer->buffer, dataBuffer->size);
    } else {
        response = context->NewStringLen((char *)dataBuffer->buffer, dataBuffer->size);
    }
    if (JS_IsException(response))
        goto fail;
 done:
    jsFree(context, buffer);
    buffer = NULL;
    pclose(f);
    f = NULL;
    dynamicBufferFree(dataBuffer);
    dataBuffer = NULL;

    if (fullFlag) {
        returnValueObject = context->NewObject();
        if (JS_IsException(returnValueObject))
            goto fail;
        context->DefinePropertyValueStr(returnValueObject, CSTR("response"),
                                  response,
                                  JS_PROP_C_W_E);
        if (!JS_IsNull(response)) {
            context->DefinePropertyValueStr(returnValueObject, CSTR("responseHeaders"),
                                      context->NewStringLen((char *)headerBuffer->buffer,
                                                      headerBuffer->size),
                                      JS_PROP_C_W_E);
            context->DefinePropertyValueStr(returnValueObject, CSTR("status"),
                                      context->NewInt32(status),
                                      JS_PROP_C_W_E);
        }
    } else {
        returnValueObject = response;
    }
    dynamicBufferFree(headerBuffer);
    return returnValueObject;
 fail:
    if (f)
        pclose(f);
    jsFree(context, buffer);
    if (dataBuffer)
        dynamicBufferFree(dataBuffer);
    if (headerBuffer)
        dynamicBufferFree(headerBuffer);
    context->FreeValue(response);
    return JS_EXCEPTION;
}

static JSClassDef jsStdFileClass = {
    "FILE",
    .finalizer = jsStdFileFinalizer,
};

static const JSCFunctionListEntry jsStdErrorProperties[] = {
    /* various errno values */
#define DEF(x) JS_PROP_INT32_DEF(#x, x, JS_PROP_CONFIGURABLE )
    DEF(EINVAL),
    DEF(EIO),
    DEF(EACCES),
    DEF(EEXIST),
    DEF(ENOSPC),
    DEF(ENOSYS),
    DEF(EBUSY),
    DEF(ENOENT),
    DEF(EPERM),
    DEF(EPIPE),
    DEF(EBADF),
#undef DEF
};

static const JSCFunctionListEntry jsStdFunctions[] = {
    JS_CFUNC_DEF("exit", 1, jsStdExit ),
    JS_CFUNC_DEF("gc", 0, jsStdGc ),
    JS_CFUNC_DEF("evalScript", 1, js_evalScript ),
    JS_CFUNC_DEF("loadScript", 1, js_loadScript ),
    JS_CFUNC_DEF("getenv", 1, jsStdGetenv ),
    JS_CFUNC_DEF("setenv", 2, jsStdSetenv ),
    JS_CFUNC_DEF("unsetenv", 1, jsStdUnsetenv ),
    JS_CFUNC_DEF("getenviron", 1, jsStdGetenviron ),
    JS_CFUNC_DEF("urlGet", 1, js_std_urlGet ),
    JS_CFUNC_DEF("loadFile", 1, js_std_loadFile ),
    JS_CFUNC_DEF("strerror", 1, jsStdStrerror ),
    JS_CFUNC_DEF("parseExtJSON", 1, js_std_parseExtJSON ),

    /* FILE I/O */
    JS_CFUNC_DEF("open", 2, jsStdOpen ),
    JS_CFUNC_DEF("popen", 2, jsStdPopen ),
    JS_CFUNC_DEF("fdopen", 2, jsStdFdopen ),
    JS_CFUNC_DEF("tmpfile", 0, jsStdTmpfile ),
    JS_CFUNC_MAGIC_DEF("puts", 1, jsStdFilePuts, 0 ),
    JS_CFUNC_DEF("printf", 1, jsStdPrintf ),
    JS_CFUNC_DEF("sprintf", 1, jsStdSprintf ),
    JS_PROP_INT32_DEF("SEEK_SET", SEEK_SET, JS_PROP_CONFIGURABLE ),
    JS_PROP_INT32_DEF("SEEK_CUR", SEEK_CUR, JS_PROP_CONFIGURABLE ),
    JS_PROP_INT32_DEF("SEEK_END", SEEK_END, JS_PROP_CONFIGURABLE ),
    JS_OBJECT_DEF("Error", jsStdErrorProperties, countof(jsStdErrorProperties), JS_PROP_CONFIGURABLE),
    JS_CFUNC_DEF("__printObject", 1, js_std_file_printObject ),
    JS_CFUNC_DEF("__sprintObject", 1, js_std_file_sprintObject ),
};

static const JSCFunctionListEntry jsStdFilePrototypeFunctions[] = {
    JS_CFUNC_DEF("close", 0, jsStdFileClose ),
    JS_CFUNC_MAGIC_DEF("puts", 1, jsStdFilePuts, 1 ),
    JS_CFUNC_DEF("printf", 1, jsStdFilePrintf ),
    JS_CFUNC_DEF("flush", 0, jsStdFileFlush ),
    JS_CFUNC_MAGIC_DEF("tell", 0, jsStdFileTell, 0 ),
    JS_CFUNC_MAGIC_DEF("tello", 0, jsStdFileTell, 1 ),
    JS_CFUNC_DEF("seek", 2, jsStdFileSeek ),
    JS_CFUNC_DEF("eof", 0, jsStdFileEof ),
    JS_CFUNC_DEF("fileno", 0, jsStdFileFileno ),
    JS_CFUNC_DEF("error", 0, jsStdFileError ),
    JS_CFUNC_DEF("clearerr", 0, jsStdFileClearerr ),
    JS_CFUNC_MAGIC_DEF("read", 3, jsStdFileReadWrite, 0 ),
    JS_CFUNC_MAGIC_DEF("write", 3, jsStdFileReadWrite, 1 ),
    JS_CFUNC_DEF("getline", 0, jsStdFileGetline ),
    JS_CFUNC_DEF("readAsString", 0, js_std_file_readAsString ),
    JS_CFUNC_DEF("getByte", 0, js_std_file_getByte ),
    JS_CFUNC_DEF("putByte", 1, js_std_file_putByte ),
    /* setvbuf, ...  */
};

static int jsStdInitialize(JSContext *context, JSModuleDef *m)
{
    JSValue prototype;

    /* FILE class */
    /* the class ID is created once */
    JS_NewClassID(&jsStdFileClassId, context->GetRuntime()->GetRuntimePal());
    /* the class is created once per runtime */
    context->GetRuntime()->NewClass(jsStdFileClassId, &jsStdFileClass);
    prototype = context->NewObject();
    context->SetPropertyFunctionList(prototype, jsStdFilePrototypeFunctions,
                               countof(jsStdFilePrototypeFunctions));
    context->SetClassProto(jsStdFileClassId, prototype);

    context->SetModuleExportList(m, jsStdFunctions,
                           countof(jsStdFunctions));
    context->SetModuleExport(m, CSTR("in"), jsNewStdFile(context, stdin, FALSE, FALSE));
    context->SetModuleExport(m, CSTR("out"), jsNewStdFile(context, stdout, FALSE, FALSE));
    context->SetModuleExport(m, CSTR("err"), jsNewStdFile(context, stderr, FALSE, FALSE));
    return 0;
}

JSModuleDef *jsInitializeModuleStd(JSContext *context, const char *module_name)
{
    JSModuleDef *m;
    m = context->NewCModule(CString::FromNul(module_name, CSTRING_MAX_LEN), jsStdInitialize);
    if (!m)
        return NULL;
    context->AddModuleExportList(m, jsStdFunctions, countof(jsStdFunctions));
    context->AddModuleExport(m, CSTR("in"));
    context->AddModuleExport(m, CSTR("out"));
    context->AddModuleExport(m, CSTR("err"));
    return m;
}

/**********************************************************/
/* 'os' object */

static JSValue jsOsOpen(JSContext *context, JSValueConst thisValue,
                          int argumentCount, JSValueConst *argumentValues)
{
    const char *filename;
    int flags, mode, returnValue;

    filename = context->ToCString(argumentValues[0]);
    if (!filename)
        return JS_EXCEPTION;
    if (context->ToInt32(&flags, argumentValues[1]))
        goto fail;
    if (argumentCount >= 3 && !JS_IsUndefined(argumentValues[2])) {
        if (context->ToInt32(&mode, argumentValues[2])) {
        fail:
            context->FreeCString(filename);
            return JS_EXCEPTION;
        }
    } else {
        mode = 0666;
    }
#if defined(_WIN32)
    /* force binary mode by default */
    if (!(flags & O_TEXT))
        flags |= O_BINARY;
#endif
    returnValue = jsGetErrno(open(filename, flags, mode));
    context->FreeCString(filename);
    return context->NewInt32(returnValue);
}

static JSValue jsOsClose(JSContext *context, JSValueConst thisValue,
                           int argumentCount, JSValueConst *argumentValues)
{
    int functionDefinition, returnValue;
    if (context->ToInt32(&functionDefinition, argumentValues[0]))
        return JS_EXCEPTION;
    returnValue = jsGetErrno(close(functionDefinition));
    return context->NewInt32(returnValue);
}

static JSValue jsOsSeek(JSContext *context, JSValueConst thisValue,
                          int argumentCount, JSValueConst *argumentValues)
{
    int functionDefinition, whence;
    int64_t position, returnValue;
    BOOL isBigint;

    if (context->ToInt32(&functionDefinition, argumentValues[0]))
        return JS_EXCEPTION;
    isBigint = context->IsBigInt(argumentValues[1]);
    if (context->ToInt64Ext(&position, argumentValues[1]))
        return JS_EXCEPTION;
    if (context->ToInt32(&whence, argumentValues[2]))
        return JS_EXCEPTION;
    returnValue = lseek(functionDefinition, position, whence);
    if (returnValue == -1)
        returnValue = -errno;
    if (isBigint)
        return context->NewBigInt64(returnValue);
    else
        return context->NewInt64(returnValue);
}

static JSValue jsOsReadWrite(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues, int magic)
{
    int functionDefinition;
    uint64_t position, length;
    size_t size;
    ssize_t returnValue;
    uint8_t *buffer;

    if (context->ToInt32(&functionDefinition, argumentValues[0]))
        return JS_EXCEPTION;
    if (context->ToIndex(&position, argumentValues[2]))
        return JS_EXCEPTION;
    if (context->ToIndex(&length, argumentValues[3]))
        return JS_EXCEPTION;
    buffer = context->GetArrayBuffer(&size, argumentValues[1]);
    if (!buffer)
        return JS_EXCEPTION;
    if (position + length > size)
        return context->ThrowRangeError("read/write array buffer overflow");
    if (magic)
        returnValue = jsGetErrno(write(functionDefinition, buffer + position, length));
    else
        returnValue = jsGetErrno(read(functionDefinition, buffer + position, length));
    return context->NewInt64(returnValue);
}

static JSValue jsOsIsatty(JSContext *context, JSValueConst thisValue,
                            int argumentCount, JSValueConst *argumentValues)
{
    int functionDefinition;
    if (context->ToInt32(&functionDefinition, argumentValues[0]))
        return JS_EXCEPTION;
    return context->NewBool(isatty(functionDefinition));
}

#if defined(_WIN32)
static JSValue js_os_ttyGetWinSize(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    int functionDefinition;
    HANDLE handle;
    CONSOLE_SCREEN_BUFFER_INFO info;
    JSValue object;

    if (context->ToInt32(&functionDefinition, argumentValues[0]))
        return JS_EXCEPTION;
    handle = (HANDLE)_get_osfhandle(functionDefinition);

    if (!GetConsoleScreenBufferInfo(handle, &info))
        return JS_NULL;
    object = context->NewArray();
    if (JS_IsException(object))
        return object;
    context->DefinePropertyValueUint32(object, 0, context->NewInt32(info.dwSize.X), JS_PROP_C_W_E);
    context->DefinePropertyValueUint32(object, 1, context->NewInt32(info.dwSize.Y), JS_PROP_C_W_E);
    return object;
}

/* Windows 10 built-in VT100 emulation */
#define __ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#define __ENABLE_VIRTUAL_TERMINAL_INPUT 0x0200

static JSValue js_os_ttySetRaw(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues)
{
    int functionDefinition;
    HANDLE handle;

    if (context->ToInt32(&functionDefinition, argumentValues[0]))
        return JS_EXCEPTION;
    handle = (HANDLE)_get_osfhandle(functionDefinition);
    SetConsoleMode(handle, ENABLE_WINDOW_INPUT | __ENABLE_VIRTUAL_TERMINAL_INPUT);
    _setmode(functionDefinition, _O_BINARY);
    if (functionDefinition == 0) {
        handle = (HANDLE)_get_osfhandle(1); /* corresponding output */
        SetConsoleMode(handle, ENABLE_PROCESSED_OUTPUT | ENABLE_WRAP_AT_EOL_OUTPUT | __ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
    return JS_UNDEFINED;
}
#else
static JSValue js_os_ttyGetWinSize(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    int functionDefinition;
    struct winsize ws;
    JSValue object;

    if (context->ToInt32(&functionDefinition, argumentValues[0]))
        return JS_EXCEPTION;
    if (ioctl(functionDefinition, TIOCGWINSZ, &ws) == 0 &&
        ws.wsCol >= 4 && ws.wsRow >= 4) {
        object = context->NewArray();
        if (JS_IsException(object))
            return object;
        context->DefinePropertyValueUint32(object, 0, context->NewInt32(ws.wsCol), JS_PROP_C_W_E);
        context->DefinePropertyValueUint32(object, 1, context->NewInt32(ws.wsRow), JS_PROP_C_W_E);
        return object;
    } else {
        return JS_NULL;
    }
}

static struct termios oldtty;

static void termExit(void)
{
    tcsetattr(0, TCSANOW, &oldtty);
}

/* XXX: should add a way to go back to normal mode */
static JSValue js_os_ttySetRaw(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues)
{
    struct termios tty;
    int functionDefinition;

    if (context->ToInt32(&functionDefinition, argumentValues[0]))
        return JS_EXCEPTION;

    memset(&tty, 0, sizeof(tty));
    tcgetattr(functionDefinition, &tty);
    oldtty = tty;

    tty.cIflag &= ~(IGNBRK|BRKINT|PARMRK|ISTRIP
                          |INLCR|IGNCR|ICRNL|IXON);
    tty.cOflag |= OPOST;
    tty.cLflag &= ~(ECHO|ECHONL|ICANON|IEXTEN);
    tty.cCflag &= ~(CSIZE|PARENB);
    tty.cCflag |= CS8;
    tty.cCc[VMIN] = 1;
    tty.cCc[VTIME] = 0;

    tcsetattr(functionDefinition, TCSANOW, &tty);

    atexit(termExit);
    return JS_UNDEFINED;
}

#endif /* !_WIN32 */

static JSValue jsOsRemove(JSContext *context, JSValueConst thisValue,
                            int argumentCount, JSValueConst *argumentValues)
{
    const char *filename;
    int returnValue;

    filename = context->ToCString(argumentValues[0]);
    if (!filename)
        return JS_EXCEPTION;
#if defined(_WIN32)
    {
        struct stat st;
        if (stat(filename, &st) == 0 && S_ISDIR(st.st_mode)) {
            returnValue = rmdir(filename);
        } else {
            returnValue = unlink(filename);
        }
    }
#else
    returnValue = remove(filename);
#endif
    returnValue = jsGetErrno(returnValue);
    context->FreeCString(filename);
    return context->NewInt32(returnValue);
}

static JSValue jsOsRename(JSContext *context, JSValueConst thisValue,
                            int argumentCount, JSValueConst *argumentValues)
{
    const char *oldpath, *newpath;
    int returnValue;

    oldpath = context->ToCString(argumentValues[0]);
    if (!oldpath)
        return JS_EXCEPTION;
    newpath = context->ToCString(argumentValues[1]);
    if (!newpath) {
        context->FreeCString(oldpath);
        return JS_EXCEPTION;
    }
    returnValue = jsGetErrno(rename(oldpath, newpath));
    context->FreeCString(oldpath);
    context->FreeCString(newpath);
    return context->NewInt32(returnValue);
}

static BOOL isMainThread(JSRuntime *runtime)
{
    JSThreadState *ts = (JSThreadState*)runtime->GetRuntimeOpaque();
    return !ts->recvPipe;
}

static JSOSRWHandler *findRh(JSThreadState *ts, int functionDefinition)
{
    JSOSRWHandler *rh;
    struct listHead *el;

    listForEach(el, &ts->osRwHandlers) {
        rh = listEntry(el, JSOSRWHandler, link);
        if (rh->functionDefinition == functionDefinition)
            return rh;
    }
    return NULL;
}

static void freeRwHandler(JSRuntime *runtime, JSOSRWHandler *rh)
{
    int i;
    listDel(&rh->link);
    for(i = 0; i < 2; i++) {
        runtime->FreeValue(rh->rwFunction[i]);
    }
    runtime->Free(rh);
}

static JSValue js_os_setReadHandler(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSRuntime *runtime = context->GetRuntime();
    JSThreadState *ts = (JSThreadState*)runtime->GetRuntimeOpaque();
    JSOSRWHandler *rh;
    int functionDefinition;
    JSValueConst func;

    if (context->ToInt32(&functionDefinition, argumentValues[0]))
        return JS_EXCEPTION;
    func = argumentValues[1];
    if (JS_IsNull(func)) {
        rh = findRh(ts, functionDefinition);
        if (rh) {
            context->FreeValue(rh->rwFunction[magic]);
            rh->rwFunction[magic] = JS_NULL;
            if (JS_IsNull(rh->rwFunction[0]) &&
                JS_IsNull(rh->rwFunction[1])) {
                /* remove the entry */
                freeRwHandler(context->GetRuntime(), rh);
            }
        }
    } else {
        if (!JS_IsFunction(context, func))
            return context->ThrowTypeError("not a function");
        rh = findRh(ts, functionDefinition);
        if (!rh) {
            rh = (JSOSRWHandler*)jsMallocz(context, sizeof(*rh));
            if (!rh)
                return JS_EXCEPTION;
            rh->functionDefinition = functionDefinition;
            rh->rwFunction[0] = JS_NULL;
            rh->rwFunction[1] = JS_NULL;
            listAddTail(&rh->link, &ts->osRwHandlers);
        }
        context->FreeValue(rh->rwFunction[magic]);
        rh->rwFunction[magic] = context->DupValue(func);
    }
    return JS_UNDEFINED;
}

static JSOSSignalHandler *findShape(JSThreadState *ts, int signatureNumber)
{
    JSOSSignalHandler *shape;
    struct listHead *el;
    listForEach(el, &ts->osSignalHandlers) {
        shape = listEntry(el, JSOSSignalHandler, link);
        if (shape->signatureNumber == signatureNumber)
            return shape;
    }
    return NULL;
}

static void freeShape(JSRuntime *runtime, JSOSSignalHandler *shape)
{
    listDel(&shape->link);
    runtime->FreeValue(shape->func);
    runtime->Free(shape);
}

static void osSignalHandler(int signatureNumber)
{
    osPendingSignals |= ((uint64_t)1 << signatureNumber);
}

#if defined(_WIN32)
typedef void (*sighandler_t)(int signatureNumber);
#endif

static JSValue jsOsSignal(JSContext *context, JSValueConst thisValue,
                            int argumentCount, JSValueConst *argumentValues)
{
    JSRuntime *runtime = context->GetRuntime();
    JSThreadState *ts = (JSThreadState*)runtime->GetRuntimeOpaque();
    JSOSSignalHandler *shape;
    uint32_t signatureNumber;
    JSValueConst func;
    sighandler_t handler;

    if (!isMainThread(runtime))
        return context->ThrowTypeError("signal handler can only be set in the main thread");

    if (context->ToUint32(&signatureNumber, argumentValues[0]))
        return JS_EXCEPTION;
    if (signatureNumber >= 64)
        return context->ThrowRangeError("invalid signal number");
    func = argumentValues[1];
    /* func = null: SIG_DFL, func = undefined, SIG_IGN */
    if (JS_IsNull(func) || JS_IsUndefined(func)) {
        shape = findShape(ts, signatureNumber);
        if (shape) {
            freeShape(context->GetRuntime(), shape);
        }
        if (JS_IsNull(func))
            handler = SIG_DFL;
        else
            handler = SIG_IGN;
        signal(signatureNumber, handler);
    } else {
        if (!JS_IsFunction(context, func))
            return context->ThrowTypeError("not a function");
        shape = findShape(ts, signatureNumber);
        if (!shape) {
            shape = (JSOSSignalHandler*)jsMallocz(context, sizeof(*shape));
            if (!shape)
                return JS_EXCEPTION;
            shape->signatureNumber = signatureNumber;
            listAddTail(&shape->link, &ts->osSignalHandlers);
        }
        context->FreeValue(shape->func);
        shape->func = context->DupValue(func);
        signal(signatureNumber, osSignalHandler);
    }
    return JS_UNDEFINED;
}

static int64_t getTimeMilliseconds(JSRuntime *runtime)
{
    JSPalTime tv;
    jspal_get_time_monotonic(runtime->GetRuntimePal(), &tv);
    return (int64_t)tv.tv_sec * 1000 + (tv.tv_usec / 1000);
}

static int64_t getTimeNanoseconds(JSRuntime *runtime)
{
    JSPalTime tv;
    jspal_get_time_monotonic(runtime->GetRuntimePal(), &tv);
    return (int64_t)tv.tv_sec * 1000000000 + (tv.tv_usec * 1000);
}

static JSValue jsOsNow(JSContext *context, JSValue thisValue,
                         int argumentCount, JSValue *argumentValues)
{
    return context->NewFloat64((double)getTimeNanoseconds(context->GetRuntime()) / 1e6);
}

static void freeTimer(JSRuntime *runtime, JSOSTimer *th)
{
    listDel(&th->link);
    runtime->FreeValue(th->func);
    runtime->Free(th);
}

static JSValue js_os_setTimeout(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    JSRuntime *runtime = context->GetRuntime();
    JSThreadState *ts = (JSThreadState*)runtime->GetRuntimeOpaque();
    int64_t delay;
    JSValueConst func;
    JSOSTimer *th;

    func = argumentValues[0];
    if (!JS_IsFunction(context, func))
        return context->ThrowTypeError("not a function");
    if (context->ToInt64(&delay, argumentValues[1]))
        return JS_EXCEPTION;
    th = (JSOSTimer*)jsMallocz(context, sizeof(*th));
    if (!th)
        return JS_EXCEPTION;
    th->timer_id = ts->nextTimerId;
    if (ts->nextTimerId == INT32_MAX)
        ts->nextTimerId = 1;
    else
        ts->nextTimerId++;
    th->timeout = getTimeMilliseconds(runtime) + delay;
    th->func = context->DupValue(func);
    listAddTail(&th->link, &ts->osTimers);
    return context->NewInt32(th->timer_id);
}

static JSOSTimer *findTimerById(JSThreadState *ts, int timer_id)
{
    struct listHead *el;
    if (timer_id <= 0)
        return NULL;
    listForEach(el, &ts->osTimers) {
        JSOSTimer *th = listEntry(el, JSOSTimer, link);
        if (th->timer_id == timer_id)
            return th;
    }
    return NULL;
}

static JSValue js_os_clearTimeout(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    JSRuntime *runtime = context->GetRuntime();
    JSThreadState *ts = (JSThreadState*)runtime->GetRuntimeOpaque();
    JSOSTimer *th;
    int timer_id;

    if (context->ToInt32(&timer_id, argumentValues[0]))
        return JS_EXCEPTION;
    th = findTimerById(ts, timer_id);
    if (!th)
        return JS_UNDEFINED;
    freeTimer(runtime, th);
    return JS_UNDEFINED;
}

/* return a promise */
static JSValue js_os_sleepAsync(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    JSRuntime *runtime = context->GetRuntime();
    JSThreadState *ts = (JSThreadState*)runtime->GetRuntimeOpaque();
    int64_t delay;
    JSOSTimer *th;
    JSValue promise, resolvingFunctions[2];

    if (context->ToInt64(&delay, argumentValues[0]))
        return JS_EXCEPTION;
    promise = context->NewPromiseCapability(resolvingFunctions);
    if (JS_IsException(promise))
        return JS_EXCEPTION;

    th = (JSOSTimer*)jsMallocz(context, sizeof(*th));
    if (!th) {
        context->FreeValue(promise);
        context->FreeValue(resolvingFunctions[0]);
        context->FreeValue(resolvingFunctions[1]);
        return JS_EXCEPTION;
    }
    th->timer_id = -1;
    th->timeout = getTimeMilliseconds(runtime) + delay;
    th->func = context->DupValue(resolvingFunctions[0]);
    listAddTail(&th->link, &ts->osTimers);
    context->FreeValue(resolvingFunctions[0]);
    context->FreeValue(resolvingFunctions[1]);
    return promise;
}

static void callHandler(JSContext *context, JSValueConst func)
{
    JSValue returnValue, func1;
    /* 'func' might be destroyed when calling itself (if it frees the
       handler), so must take extra care */
    func1 = context->DupValue(func);
    returnValue = context->Call(func1, JS_UNDEFINED, 0, NULL);
    context->FreeValue(func1);
    if (JS_IsException(returnValue))
        jsStdDumpError(context);
    context->FreeValue(returnValue);
}

#ifdef USE_WORKER

#ifdef _WIN32

static int jsWakerInitialize(JSWaker *w)
{
    w->handle = CreateEvent(NULL, TRUE, FALSE, NULL);
    return w->handle ? 0 : -1;
}

static void jsWakerSignal(JSWaker *w)
{
    SetEvent(w->handle);
}

static void jsWakerClear(JSWaker *w)
{
    ResetEvent(w->handle);
}

static void jsWakerClose(JSWaker *w)
{
    CloseHandle(w->handle);
    w->handle = INVALID_HANDLE_VALUE;
}

#else // !_WIN32

static int jsWakerInitialize(JSWaker *w)
{
    int fds[2];

    if (pipe(fds) < 0)
        return -1;
    fcntl(fds[0], F_SETFL, fcntl(fds[0], F_GETFL) | O_NONBLOCK);
    fcntl(fds[1], F_SETFL, fcntl(fds[1], F_GETFL) | O_NONBLOCK);
    w->readFunctionDefinition = fds[0];
    w->writeFunctionDefinition = fds[1];
    return 0;
}

static void jsWakerSignal(JSWaker *w)
{
    int returnValue;

    for(;;) {
        returnValue = write(w->writeFunctionDefinition, "", 1);
        if (returnValue == 1)
            break;
        /* if errno = EAGAIN the pipe is full and we consider it is
           likely that the poll() will be waked anyway, so we don't
           need to block */
        if (returnValue < 0 && errno != EINTR)
            break;
    }
}

static void jsWakerClear(JSWaker *w)
{
    uint8_t buffer[16];
    int returnValue;

    for(;;) {
        returnValue = read(w->readFunctionDefinition, buffer, sizeof(buffer));
        if (returnValue >= 0)
            break;
        if (errno != EAGAIN && errno != EINTR)
            break;
    }
}

static void jsWakerClose(JSWaker *w)
{
    close(w->readFunctionDefinition);
    close(w->writeFunctionDefinition);
    w->readFunctionDefinition = -1;
    w->writeFunctionDefinition = -1;
}

#endif // _WIN32

static void jsFreeMessage(JSWorkerMessage *msg);

/* return 1 if a message was handled, 0 if no message */
static int handlePostedMessage(JSRuntime *runtime, JSContext *context,
                                 JSWorkerMessageHandler *port)
{
    JSPal *pal = runtime->GetRuntimePal();
    JSWorkerMessagePipe *ps = port->recvPipe;
    int returnValue;
    struct listHead *el;
    JSWorkerMessage *msg;
    JSValue object, dataObject, func, retval;

    pthread_mutex_lock(&ps->mutex);
    if (!listEmpty(&ps->msgQueue)) {
        el = ps->msgQueue.next;
        msg = listEntry(el, JSWorkerMessage, link);

        /* remove the message from the queue */
        listDel(&msg->link);

        if (listEmpty(&ps->msgQueue))
            jsWakerClear(&ps->waker);

        pthread_mutex_unlock(&ps->mutex);

        /* 'func' might be destroyed when calling itself (if it frees the
           handler), so must take extra care */
        func = context->DupValue(port->onMessageFunction);

        dataObject = context->ReadObject(msg->data, msg->data_len,
                                 JS_READ_OBJ_SAB | JS_READ_OBJ_REFERENCE);

        jsFreeMessage(msg);

        if (JS_IsException(dataObject))
            goto fail;
        object = context->NewObject();
        if (JS_IsException(object)) {
            context->FreeValue(dataObject);
            goto fail;
        }
        context->DefinePropertyValueStr(object, CSTR("data"), dataObject, JS_PROP_C_W_E);

        retval = context->Call(func, JS_UNDEFINED, 1, (JSValueConst *)&object);
        context->FreeValue(object);
        if (JS_IsException(retval)) {
        fail:
            jsStdDumpError(context);
        } else {
            context->FreeValue(retval);
        }
        context->FreeValue(func);
        returnValue = 1;
    } else {
        pthread_mutex_unlock(&ps->mutex);
        returnValue = 0;
    }
    return returnValue;
}
#else
static int handlePostedMessage(JSRuntime *runtime, JSContext *context,
                                 JSWorkerMessageHandler *port)
{
    return 0;
}
#endif /* !USE_WORKER */

#if defined(_WIN32)

static int jsOsPoll(JSContext *context)
{
    JSRuntime *runtime = context->GetRuntime();
    JSThreadState *ts = (JSThreadState*)runtime->GetRuntimeOpaque();
    int minimumDelay, count;
    int64_t currentTime, delay;
    JSOSRWHandler *rh;
    struct listHead *el;
    HANDLE handles[MAXIMUM_WAIT_OBJECTS]; // 64

    /* XXX: handle signals if useful */

    delay = context->AtomicsPollWaiters();

    if (listEmpty(&ts->osRwHandlers) && listEmpty(&ts->osTimers) &&
        listEmpty(&ts->portList) && delay < 0) {
        return -1; /* no more events */
    }
    
    minimumDelay = 10000;
    if (delay >= 0 && delay < minimumDelay)
        minimumDelay = delay;

    if (!listEmpty(&ts->osTimers)) {
        currentTime = getTimeMilliseconds(runtime);
        listForEach(el, &ts->osTimers) {
            JSOSTimer *th = listEntry(el, JSOSTimer, link);
            delay = th->timeout - currentTime;
            if (delay <= 0) {
                JSValue func;
                /* the timer expired */
                func = th->func;
                th->func = JS_UNDEFINED;
                freeTimer(runtime, th);
                callHandler(context, func);
                context->FreeValue(func);
                return 0;
            } else if (delay < minimumDelay) {
                minimumDelay = delay;
            }
        }
    }

    count = 0;
    listForEach(el, &ts->osRwHandlers) {
        rh = listEntry(el, JSOSRWHandler, link);
        if (rh->functionDefinition == 0 && !JS_IsNull(rh->rwFunction[0])) {
            if (count == (int)countof(handles))
                break;
            handles[count++] = (HANDLE)_get_osfhandle(rh->functionDefinition); // stdin
        }
    }

    listForEach(el, &ts->portList) {
        JSWorkerMessageHandler *port = listEntry(el, JSWorkerMessageHandler, link);
        if (JS_IsNull(port->onMessageFunction))
            continue;
        if (count == (int)countof(handles))
            break;
        handles[count++] = port->recvPipe->waker.handle;
    }

    if (count < (int)countof(handles)) {
        handles[count++] = ts->atomicsAsyncWaker.handle;
    }
    
    if (count > 0) {
        DWORD returnValue, timeout = INFINITE;
        if (minimumDelay != -1)
            timeout = minimumDelay;
        returnValue = WaitForMultipleObjects(count, handles, FALSE, timeout);

        if (returnValue < count) {
            listForEach(el, &ts->osRwHandlers) {
                rh = listEntry(el, JSOSRWHandler, link);
                if (rh->functionDefinition == 0 && !JS_IsNull(rh->rwFunction[0])) {
                    callHandler(context, rh->rwFunction[0]);
                    /* must stop because the list may have been modified */
                    goto done;
                }
            }

            listForEach(el, &ts->portList) {
                JSWorkerMessageHandler *port = listEntry(el, JSWorkerMessageHandler, link);
                if (!JS_IsNull(port->onMessageFunction)) {
                    JSWorkerMessagePipe *ps = port->recvPipe;
                    if (ps->waker.handle == handles[returnValue]) {
                        if (handlePostedMessage(runtime, context, port))
                            goto done;
                    }
                }
            }

            if (ts->atomicsAsyncWaker.handle == handles[returnValue]) {
                jsWakerClear(&ts->atomicsAsyncWaker);
            }
        }
    } else {
        Sleep(minimumDelay);
    }
 done:
    return 0;
}

#else

static noInline int jsPollExpand(JSThreadState *ts)
{
    struct pollfd *newFds;
    int new_size = maximumInt(ts->pollFdsSize +
                           ts->pollFdsSize / 2, 16);
    newFds = realloc(ts->pollFds, new_size * sizeof(struct pollfd));
    if (!newFds)
        return -1;
    ts->pollFds = newFds;
    ts->pollFdsSize = new_size;
    return 0;
}

static int jsPollAddPollFunctionDefinition(JSThreadState *ts, int *pnfds, int functionDefinition, int events)
{
    struct pollfd *fds;
    int nfds;
    nfds = *pnfds;
    if (unlikely(nfds >= ts->pollFdsSize)) {
        if (jsPollExpand(ts))
            return -1;
    }
    fds = &ts->pollFds[nfds++];
    fds->functionDefinition = functionDefinition;
    fds->events = events;
    fds->revents = 0;
    *pnfds = nfds;
    return 0;
}

static int jsOsPoll(JSContext *context)
{
    JSRuntime *runtime = context->GetRuntime();
    JSThreadState *ts = runtime->GetRuntimeOpaque();
    int minimumDelay, nfds, atomicsAsyncWakerFunctionDefinitionIndex;
    int64_t currentTime, delay;
    JSOSRWHandler *rh;
    struct listHead *el;

    /* only check signals in the main thread */
    if (!ts->recvPipe &&
        unlikely(osPendingSignals != 0)) {
        JSOSSignalHandler *shape;
        uint64_t mask;

        listForEach(el, &ts->osSignalHandlers) {
            shape = listEntry(el, JSOSSignalHandler, link);
            mask = (uint64_t)1 << shape->signatureNumber;
            if (osPendingSignals & mask) {
                osPendingSignals &= ~mask;
                callHandler(context, shape->func);
                return 0;
            }
        }
    }

    delay = context->AtomicsPollWaiters();

    if (listEmpty(&ts->osRwHandlers) && listEmpty(&ts->osTimers) &&
        listEmpty(&ts->portList) && delay < 0)
        return -1; /* no more events */

    minimumDelay = 10000;
    if (delay >= 0 && delay < minimumDelay)
        minimumDelay = delay;
    
    if (!listEmpty(&ts->osTimers)) {
        currentTime = getTimeMilliseconds(runtime);
        listForEach(el, &ts->osTimers) {
            JSOSTimer *th = listEntry(el, JSOSTimer, link);
            delay = th->timeout - currentTime;
            if (delay <= 0) {
                JSValue func;
                /* the timer expired */
                func = th->func;
                th->func = JS_UNDEFINED;
                freeTimer(runtime, th);
                callHandler(context, func);
                context->FreeValue(func);
                return 0;
            } else if (delay < minimumDelay) {
                minimumDelay = delay;
            }
        }
    }
    
    nfds = 0;
    listForEach(el, &ts->osRwHandlers) {
        int events;

        rh = listEntry(el, JSOSRWHandler, link);
        events = 0;
        if (!JS_IsNull(rh->rwFunction[0]))
            events |= POLLIN;
        if (!JS_IsNull(rh->rwFunction[1]))
            events |= POLLOUT;
        if (events) {
            rh->pollFunctionDefinitionIndex = nfds;
            if (jsPollAddPollFunctionDefinition(ts, &nfds, rh->functionDefinition, events))
                return -1;
        }
    }

    listForEach(el, &ts->portList) {
        JSWorkerMessageHandler *port = listEntry(el, JSWorkerMessageHandler, link);
        if (!JS_IsNull(port->onMessageFunction)) {
            JSWorkerMessagePipe *ps = port->recvPipe;
            port->pollFunctionDefinitionIndex = nfds;
            if (jsPollAddPollFunctionDefinition(ts, &nfds, ps->waker.readFunctionDefinition, POLLIN))
                return -1;
        }
    }

    atomicsAsyncWakerFunctionDefinitionIndex = nfds;
    if (jsPollAddPollFunctionDefinition(ts, &nfds, ts->atomicsAsyncWaker.readFunctionDefinition, POLLIN))
        return -1;

    nfds = poll(ts->pollFds, nfds, minimumDelay);
    if (nfds > 0) {
        listForEach(el, &ts->osRwHandlers) {
            rh = listEntry(el, JSOSRWHandler, link);
            if (!JS_IsNull(rh->rwFunction[0]) &&
                (ts->pollFds[rh->pollFunctionDefinitionIndex].revents & (POLLERR | POLLHUP | POLLNVAL | POLLIN))) {
                callHandler(context, rh->rwFunction[0]);
                /* must stop because the list may have been modified */
                goto done;
            }
            if (!JS_IsNull(rh->rwFunction[1]) &&
                (ts->pollFds[rh->pollFunctionDefinitionIndex].revents & (POLLERR | POLLHUP | POLLNVAL | POLLOUT))) {
                callHandler(context, rh->rwFunction[1]);
                /* must stop because the list may have been modified */
                goto done;
            }
        }

        listForEach(el, &ts->portList) {
            JSWorkerMessageHandler *port = listEntry(el, JSWorkerMessageHandler, link);
            if (!JS_IsNull(port->onMessageFunction)) {
                if (ts->pollFds[port->pollFunctionDefinitionIndex].revents != 0) {
                    if (handlePostedMessage(runtime, context, port))
                        goto done;
                }
            }
        }
        if (ts->pollFds[atomicsAsyncWakerFunctionDefinitionIndex].revents != 0) {
            jsWakerClear(&ts->atomicsAsyncWaker);
        }
    }
 done:
    return 0;
}
#endif /* !_WIN32 */

static JSValue makeObjectError(JSContext *context,
                              JSValue object,
                              int error)
{
    JSValue array;
    if (JS_IsException(object))
        return object;
    array = context->NewArray();
    if (JS_IsException(array))
        return JS_EXCEPTION;
    context->DefinePropertyValueUint32(array, 0, object,
                                 JS_PROP_C_W_E);
    context->DefinePropertyValueUint32(array, 1, context->NewInt32(error),
                                 JS_PROP_C_W_E);
    return array;
}

static JSValue makeStringError(JSContext *context,
                                 const char *buffer,
                                 int error)
{
    return makeObjectError(context, context->NewString(CString::FromNul(buffer, CSTRING_MAX_LEN)), error);
}

/* return [cwd, errorcode] */
static JSValue jsOsGetcwd(JSContext *context, JSValueConst thisValue,
                            int argumentCount, JSValueConst *argumentValues)
{
    char buffer[PATH_MAX];
    int error;

    if (!getcwd(buffer, sizeof(buffer))) {
        buffer[0] = '\0';
        error = errno;
    } else {
        error = 0;
    }
    return makeStringError(context, buffer, error);
}

static JSValue jsOsChdir(JSContext *context, JSValueConst thisValue,
                           int argumentCount, JSValueConst *argumentValues)
{
    const char *target;
    int error;

    target = context->ToCString(argumentValues[0]);
    if (!target)
        return JS_EXCEPTION;
    error = jsGetErrno(chdir(target));
    context->FreeCString(target);
    return context->NewInt32(error);
}

static JSValue jsOsMkdir(JSContext *context, JSValueConst thisValue,
                           int argumentCount, JSValueConst *argumentValues)
{
    int mode, returnValue;
    const char *path;

    if (argumentCount >= 2) {
        if (context->ToInt32(&mode, argumentValues[1]))
            return JS_EXCEPTION;
    } else {
        mode = 0777;
    }
    path = context->ToCString(argumentValues[0]);
    if (!path)
        return JS_EXCEPTION;
#if defined(_WIN32)
    (void)mode;
    returnValue = jsGetErrno(mkdir(path));
#else
    returnValue = jsGetErrno(mkdir(path, mode));
#endif
    context->FreeCString(path);
    return context->NewInt32(returnValue);
}

/* return [array, errorcode] */
static JSValue jsOsReaddir(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    const char *path;
    DIR *f;
    struct dirent *d;
    JSValue object;
    int error;
    uint32_t length;

    path = context->ToCString(argumentValues[0]);
    if (!path)
        return JS_EXCEPTION;
    object = context->NewArray();
    if (JS_IsException(object)) {
        context->FreeCString(path);
        return JS_EXCEPTION;
    }
    f = opendir(path);
    if (!f)
        error = errno;
    else
        error = 0;
    context->FreeCString(path);
    if (!f)
        goto done;
    length = 0;
    for(;;) {
        errno = 0;
        d = readdir(f);
        if (!d) {
            error = errno;
            break;
        }
        context->DefinePropertyValueUint32(object, length++,
                                     context->NewString(CString::FromArray(d->d_name)),
                                     JS_PROP_C_W_E);
    }
    closedir(f);
 done:
    return makeObjectError(context, object, error);
}

#if !defined(_WIN32)
static int64_t timespecToMilliseconds(const struct timespec *tv)
{
    return (int64_t)tv->tv_sec * 1000 + (tv->tv_nsec / 1000000);
}
#endif

/* return [obj, errcode] */
static JSValue jsOsStat(JSContext *context, JSValueConst thisValue,
                          int argumentCount, JSValueConst *argumentValues, int isLstat)
{
    const char *path;
    int error, result;
    struct stat st;
    JSValue object;

    path = context->ToCString(argumentValues[0]);
    if (!path)
        return JS_EXCEPTION;
#if defined(_WIN32)
    result = stat(path, &st);
#else
    if (isLstat)
        result = lstat(path, &st);
    else
        result = stat(path, &st);
#endif
    if (result < 0)
        error = errno;
    else
        error = 0;
    context->FreeCString(path);
    if (result < 0) {
        object = JS_NULL;
    } else {
        object = context->NewObject();
        if (JS_IsException(object))
            return JS_EXCEPTION;
        context->DefinePropertyValueStr(object, CSTR("dev"),
                                  context->NewInt64(st.st_dev),
                                  JS_PROP_C_W_E);
        context->DefinePropertyValueStr(object, CSTR("ino"),
                                  context->NewInt64(st.st_ino),
                                  JS_PROP_C_W_E);
        context->DefinePropertyValueStr(object, CSTR("mode"),
                                  context->NewInt32(st.st_mode),
                                  JS_PROP_C_W_E);
        context->DefinePropertyValueStr(object, CSTR("nlink"),
                                  context->NewInt64(st.st_nlink),
                                  JS_PROP_C_W_E);
        context->DefinePropertyValueStr(object, CSTR("uid"),
                                  context->NewInt64(st.st_uid),
                                  JS_PROP_C_W_E);
        context->DefinePropertyValueStr(object, CSTR("gid"),
                                  context->NewInt64(st.st_gid),
                                  JS_PROP_C_W_E);
        context->DefinePropertyValueStr(object, CSTR("rdev"),
                                  context->NewInt64(st.st_rdev),
                                  JS_PROP_C_W_E);
        context->DefinePropertyValueStr(object, CSTR("size"),
                                  context->NewInt64(st.st_size),
                                  JS_PROP_C_W_E);
#if !defined(_WIN32)
        context->DefinePropertyValueStr(object, CSTR("blocks"),
                                  context->NewInt64(st.st_blocks),
                                  JS_PROP_C_W_E);
#endif
#if defined(_WIN32)
        context->DefinePropertyValueStr(object, CSTR("atime"),
                                  context->NewInt64((int64_t)st.st_atime * 1000),
                                  JS_PROP_C_W_E);
        context->DefinePropertyValueStr(object, CSTR("mtime"),
                                  context->NewInt64((int64_t)st.st_mtime * 1000),
                                  JS_PROP_C_W_E);
        context->DefinePropertyValueStr(object, CSTR("ctime"),
                                  context->NewInt64((int64_t)st.st_ctime * 1000),
                                  JS_PROP_C_W_E);
#elif defined(__APPLE__)
        context->DefinePropertyValueStr(object, CSTR("atime"),
                                  context->NewInt64(timespecToMilliseconds(&st.st_atimespec)),
                                  JS_PROP_C_W_E);
        context->DefinePropertyValueStr(object, CSTR("mtime"),
                                  context->NewInt64(timespecToMilliseconds(&st.st_mtimespec)),
                                  JS_PROP_C_W_E);
        context->DefinePropertyValueStr(object, CSTR("ctime"),
                                  context->NewInt64(timespecToMilliseconds(&st.st_ctimespec)),
                                  JS_PROP_C_W_E);
#else
        context->DefinePropertyValueStr(object, CSTR("atime"),
                                  context->NewInt64(timespecToMilliseconds(&st.st_atim)),
                                  JS_PROP_C_W_E);
        context->DefinePropertyValueStr(object, CSTR("mtime"),
                                  context->NewInt64(timespecToMilliseconds(&st.st_mtim)),
                                  JS_PROP_C_W_E);
        context->DefinePropertyValueStr(object, CSTR("ctime"),
                                  context->NewInt64(timespecToMilliseconds(&st.st_ctim)),
                                  JS_PROP_C_W_E);
#endif
    }
    return makeObjectError(context, object, error);
}

#if !defined(_WIN32)
static void millisecondsToTimeval(struct timeval *tv, uint64_t v)
{
    tv->tv_sec = v / 1000;
    tv->tv_usec = (v % 1000) * 1000;
}
#endif

static JSValue jsOsUtimes(JSContext *context, JSValueConst thisValue,
                            int argumentCount, JSValueConst *argumentValues)
{
    const char *path;
    int64_t atime, mtime;
    int returnValue;

    if (context->ToInt64(&atime, argumentValues[1]))
        return JS_EXCEPTION;
    if (context->ToInt64(&mtime, argumentValues[2]))
        return JS_EXCEPTION;
    path = context->ToCString(argumentValues[0]);
    if (!path)
        return JS_EXCEPTION;
#if defined(_WIN32)
    {
        struct _utimbuf times;
        times.actime = atime / 1000;
        times.modtime = mtime / 1000;
        returnValue = jsGetErrno(_utime(path, &times));
    }
#else
    {
        struct timeval times[2];
        millisecondsToTimeval(&times[0], atime);
        millisecondsToTimeval(&times[1], mtime);
        returnValue = jsGetErrno(utimes(path, times));
    }
#endif
    context->FreeCString(path);
    return context->NewInt32(returnValue);
}

/* sleep(delay_ms) */
static JSValue jsOsSleep(JSContext *context, JSValueConst thisValue,
                           int argumentCount, JSValueConst *argumentValues)
{
    int64_t delay;
    int returnValue;

    if (context->ToInt64(&delay, argumentValues[0]))
        return JS_EXCEPTION;
    if (delay < 0)
        delay = 0;
#if defined(_WIN32)
    {
        if (delay > INT32_MAX)
            delay = INT32_MAX;
        Sleep(delay);
        returnValue = 0;
    }
#else
    {
        struct timespec ts;

        ts.tv_sec = delay / 1000;
        ts.tv_nsec = (delay % 1000) * 1000000;
        returnValue = jsGetErrno(nanosleep(&ts, NULL));
    }
#endif
    return context->NewInt32(returnValue);
}

#if defined(_WIN32)
static char *realpath(const char *path, char *buffer)
{
    if (!_fullpath(buffer, path, PATH_MAX)) {
        errno = ENOENT;
        return NULL;
    } else {
        return buffer;
    }
}
#endif

/* return [path, errorcode] */
static JSValue jsOsRealpath(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues)
{
    const char *path;
    char buffer[PATH_MAX], *result;
    int error;

    path = context->ToCString(argumentValues[0]);
    if (!path)
        return JS_EXCEPTION;
    result = realpath(path, buffer);
    context->FreeCString(path);
    if (!result) {
        buffer[0] = '\0';
        error = errno;
    } else {
        error = 0;
    }
    return makeStringError(context, buffer, error);
}

#if !defined(_WIN32)
static JSValue jsOsSymlink(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    const char *target, *linkpath;
    int error;

    target = context->ToCString(argumentValues[0]);
    if (!target)
        return JS_EXCEPTION;
    linkpath = context->ToCString(argumentValues[1]);
    if (!linkpath) {
        context->FreeCString(target);
        return JS_EXCEPTION;
    }
    error = jsGetErrno(symlink(target, linkpath));
    context->FreeCString(target);
    context->FreeCString(linkpath);
    return context->NewInt32(error);
}

/* return [path, errorcode] */
static JSValue jsOsReadlink(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues)
{
    const char *path;
    char buffer[PATH_MAX];
    int error;
    ssize_t result;

    path = context->ToCString(argumentValues[0]);
    if (!path)
        return JS_EXCEPTION;
    result = readlink(path, buffer, sizeof(buffer) - 1);
    if (result < 0) {
        buffer[0] = '\0';
        error = errno;
    } else {
        buffer[result] = '\0';
        error = 0;
    }
    context->FreeCString(path);
    return makeStringError(context, buffer, error);
}
#endif /* !_WIN32 */

static char **buildEnvp(JSContext *context, JSValueConst object)
{
    uint32_t length, i;
    JSPropertyEnum *tab;
    char **envp, *pair;
    const char *key, *str;
    JSValue value;
    size_t key_len, str_len;

    if (context->GetOwnPropertyNames(&tab, &length, object,
                               JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0)
        return NULL;
    envp = (char**)jsMallocz(context, sizeof(envp[0]) * ((size_t)length + 1));
    if (!envp)
        goto fail;
    for(i = 0; i < length; i++) {
        value = context->GetProperty(object, tab[i].atom);
        if (JS_IsException(value))
            goto fail;
        str = context->ToCString(value);
        context->FreeValue(value);
        if (!str)
            goto fail;
        key = context->AtomToCString(tab[i].atom);
        if (!key) {
            context->FreeCString(str);
            goto fail;
        }
        key_len = strlen(key);
        str_len = strlen(str);
        pair = (char*)jsMalloc(context, key_len + str_len + 2);
        if (!pair) {
            context->FreeCString(key);
            context->FreeCString(str);
            goto fail;
        }
        memcpy(pair, key, key_len);
        pair[key_len] = '=';
        memcpy(pair + key_len + 1, str, str_len);
        pair[key_len + 1 + str_len] = '\0';
        envp[i] = pair;
        context->FreeCString(key);
        context->FreeCString(str);
    }
 done:
    context->FreePropertyEnum(tab, length);
    return envp;
 fail:
    if (envp) {
        for(i = 0; i < length; i++)
            jsFree(context, envp[i]);
        jsFree(context, envp);
        envp = NULL;
    }
    goto done;
}

#if !defined(_WIN32)
/* execvpe is not available on non GNU systems */
static int myExecvpe(const char *filename, char **argumentValues, char **envp)
{
    char *path, *p, *p_next, *p1;
    char buffer[PATH_MAX];
    size_t filenameLength, pathLength;
    BOOL eaccesError;

    filenameLength = strlen(filename);
    if (filenameLength == 0) {
        errno = ENOENT;
        return -1;
    }
    if (strchr(filename, '/'))
        return execve(filename, argumentValues, envp);

    path = getenv("PATH");
    if (!path)
        path = (char *)"/bin:/usr/bin";
    eaccesError = FALSE;
    p = path;
    for(p = path; p != NULL; p = p_next) {
        p1 = strchr(p, ':');
        if (!p1) {
            p_next = NULL;
            pathLength = strlen(p);
        } else {
            p_next = p1 + 1;
            pathLength = p1 - p;
        }
        /* path too long */
        if ((pathLength + 1 + filenameLength + 1) > PATH_MAX)
            continue;
        memcpy(buffer, p, pathLength);
        buffer[pathLength] = '/';
        memcpy(buffer + pathLength + 1, filename, filenameLength);
        buffer[pathLength + 1 + filenameLength] = '\0';

        execve(buffer, argumentValues, envp);

        switch(errno) {
        case EACCES:
            eaccesError = TRUE;
            break;
        case ENOENT:
        case ENOTDIR:
            break;
        default:
            return -1;
        }
    }
    if (eaccesError)
        errno = EACCES;
    return -1;
}
#endif

/* exec(args[, options]) -> exitcode */
static JSValue jsOsExec(JSContext *context, JSValueConst thisValue,
                          int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst options, arguments = argumentValues[0];
    JSValue value, ret_val;
    const char **execArgumentValues, *file = NULL, *str, *cwd = NULL;
    char **envp = environ;
    uint32_t execArgumentCount, i;
    int returnValue, pid, status;
    BOOL blockFlag = TRUE, usePath = TRUE;
    static const char *stdName[3] = { "stdin", "stdout", "stderr" };
    int stdFds[3];
    uint32_t uid = -1, gid = -1;
    JSPal *pal = context->GetRuntime()->GetRuntimePal();

    value = context->GetPropertyStr(arguments, CSTR("length"));
    if (JS_IsException(value))
        return JS_EXCEPTION;
    returnValue = context->ToUint32(&execArgumentCount, value);
    context->FreeValue(value);
    if (returnValue)
        return JS_EXCEPTION;
    /* arbitrary limit to avoid overflow */
    if (execArgumentCount < 1 || execArgumentCount > 65535) {
        return context->ThrowTypeError("invalid number of arguments");
    }
    execArgumentValues = (const char**)jsMallocz(context, sizeof(execArgumentValues[0]) * (execArgumentCount + 1));
    if (!execArgumentValues)
        return JS_EXCEPTION;
    for(i = 0; i < execArgumentCount; i++) {
        value = context->GetPropertyUint32(arguments, i);
        if (JS_IsException(value))
            goto exception;
        str = context->ToCString(value);
        context->FreeValue(value);
        if (!str)
            goto exception;
        execArgumentValues[i] = str;
    }
    execArgumentValues[execArgumentCount] = NULL;

    for(i = 0; i < 3; i++)
        stdFds[i] = i;

    /* get the options, if any */
    if (argumentCount >= 2) {
        options = argumentValues[1];

        if (getBoolOption(context, &blockFlag, options, "block"))
            goto exception;
        if (getBoolOption(context, &usePath, options, "usePath"))
            goto exception;

        value = context->GetPropertyStr(options, CSTR("file"));
        if (JS_IsException(value))
            goto exception;
        if (!JS_IsUndefined(value)) {
            file = context->ToCString(value);
            context->FreeValue(value);
            if (!file)
                goto exception;
        }

        value = context->GetPropertyStr(options, CSTR("cwd"));
        if (JS_IsException(value))
            goto exception;
        if (!JS_IsUndefined(value)) {
            cwd = context->ToCString(value);
            context->FreeValue(value);
            if (!cwd)
                goto exception;
        }

        /* stdin/stdout/stderr handles */
        for(i = 0; i < 3; i++) {
            value = context->GetPropertyStr(options, CString::FromNul(stdName[i], CSTRING_MAX_LEN));
            if (JS_IsException(value))
                goto exception;
            if (!JS_IsUndefined(value)) {
                int functionDefinition;
                returnValue = context->ToInt32(&functionDefinition, value);
                context->FreeValue(value);
                if (returnValue)
                    goto exception;
                stdFds[i] = functionDefinition;
            }
        }

        value = context->GetPropertyStr(options, CSTR("env"));
        if (JS_IsException(value))
            goto exception;
        if (!JS_IsUndefined(value)) {
            envp = buildEnvp(context, value);
            context->FreeValue(value);
            if (!envp)
                goto exception;
        }

        value = context->GetPropertyStr(options, CSTR("uid"));
        if (JS_IsException(value))
            goto exception;
        if (!JS_IsUndefined(value)) {
            returnValue = context->ToUint32(&uid, value);
            context->FreeValue(value);
            if (returnValue)
                goto exception;
        }

        value = context->GetPropertyStr(options, CSTR("gid"));
        if (JS_IsException(value))
            goto exception;
        if (!JS_IsUndefined(value)) {
            returnValue = context->ToUint32(&gid, value);
            context->FreeValue(value);
            if (returnValue)
                goto exception;
        }
    }

    returnValue = jspal_process_spawn(pal, file, (char *const *)execArgumentValues,
                                     envp, cwd, stdFds, usePath, uid, gid, &pid);
    if (returnValue < 0) {
        context->ThrowTypeError("fork error");
        goto exception;
    }
    /* parent */
    if (blockFlag) {
        for(;;) {
            returnValue = jspal_process_wait(pal, pid, 0, &status);
            if (returnValue == pid) {
                if (JS_LIBC_WIFEXITED(status)) {
                    returnValue = JS_LIBC_WEXITSTATUS(status);
                    break;
                } else if (JS_LIBC_WIFSIGNALED(status)) {
                    returnValue = -JS_LIBC_WTERMSIG(status);
                    break;
                }
            }
        }
    } else {
        returnValue = pid;
    }
    ret_val = context->NewInt32(returnValue);
 done:
    context->FreeCString(file);
    context->FreeCString(cwd);
    for(i = 0; i < execArgumentCount; i++)
        context->FreeCString(execArgumentValues[i]);
    jsFree(context, execArgumentValues);
    if (envp && envp != environ) {
        char **p;
        p = envp;
        while (*p != NULL) {
            jsFree(context, *p);
            p++;
        }
        jsFree(context, envp);
    }
    return ret_val;
 exception:
    ret_val = JS_EXCEPTION;
    goto done;
}

#if !defined(_WIN32)
/* getpid() -> pid */
static JSValue jsOsGetpid(JSContext *context, JSValueConst thisValue,
                            int argumentCount, JSValueConst *argumentValues)
{
    return context->NewInt32(getpid());
}
#endif /* !_WIN32 */

/* waitpid(pid, block) -> [pid, status] */
static JSValue jsOsWaitpid(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    int pid, status, options, returnValue;
    JSValue object;

    if (context->ToInt32(&pid, argumentValues[0]))
        return JS_EXCEPTION;
    if (context->ToInt32(&options, argumentValues[1]))
        return JS_EXCEPTION;

    returnValue = jspal_process_wait(context->GetRuntime()->GetRuntimePal(),
                                   pid, options, &status);
    if (returnValue < 0) {
        status = 0;
    }

    object = context->NewArray();
    if (JS_IsException(object))
        return object;
    context->DefinePropertyValueUint32(object, 0, context->NewInt32(returnValue),
                                 JS_PROP_C_W_E);
    context->DefinePropertyValueUint32(object, 1, context->NewInt32(status),
                                 JS_PROP_C_W_E);
    return object;
}

#if !defined(_WIN32)
/* pipe() -> [read_fd, write_fd] or null if error */
static JSValue jsOsPipe(JSContext *context, JSValueConst thisValue,
                          int argumentCount, JSValueConst *argumentValues)
{
    int pipeFds[2], returnValue;
    JSValue object;

    returnValue = pipe(pipeFds);
    if (returnValue < 0)
        return JS_NULL;
    object = context->NewArray();
    if (JS_IsException(object))
        return object;
    context->DefinePropertyValueUint32(object, 0, context->NewInt32(pipeFds[0]),
                                 JS_PROP_C_W_E);
    context->DefinePropertyValueUint32(object, 1, context->NewInt32(pipeFds[1]),
                                 JS_PROP_C_W_E);
    return object;
}
#endif /* !_WIN32 */

/* kill(pid, sig) */
static JSValue jsOsKill(JSContext *context, JSValueConst thisValue,
                          int argumentCount, JSValueConst *argumentValues)
{
    int pid, sig, returnValue;

    if (context->ToInt32(&pid, argumentValues[0]))
        return JS_EXCEPTION;
    if (context->ToInt32(&sig, argumentValues[1]))
        return JS_EXCEPTION;
    returnValue = jspal_process_kill(context->GetRuntime()->GetRuntimePal(), pid, sig);
    return context->NewInt32(returnValue);
}

#if !defined(_WIN32)
/* dup(fd) */
static JSValue jsOsDuplicate(JSContext *context, JSValueConst thisValue,
                         int argumentCount, JSValueConst *argumentValues)
{
    int functionDefinition, returnValue;

    if (context->ToInt32(&functionDefinition, argumentValues[0]))
        return JS_EXCEPTION;
    returnValue = jsGetErrno(dup(functionDefinition));
    return context->NewInt32(returnValue);
}

/* dup2(fd) */
static JSValue jsOsDup2(JSContext *context, JSValueConst thisValue,
                         int argumentCount, JSValueConst *argumentValues)
{
    int functionDefinition, fd2, returnValue;

    if (context->ToInt32(&functionDefinition, argumentValues[0]))
        return JS_EXCEPTION;
    if (context->ToInt32(&fd2, argumentValues[1]))
        return JS_EXCEPTION;
    returnValue = jsGetErrno(dup2(functionDefinition, fd2));
    return context->NewInt32(returnValue);
}
#endif /* !_WIN32 */

#ifdef USE_WORKER

/* Worker */

typedef struct {
    JSWorkerMessagePipe *recvPipe;
    JSWorkerMessagePipe *sendPipe;
    JSWorkerMessageHandler *msgHandler;
} JSWorkerData;

typedef struct {
    char *filename; /* module filename */
    char *basename; /* module base name */
    JSWorkerMessagePipe *recvPipe, *sendPipe;
    int stripFlags;
} WorkerFuncArgs;

typedef struct {
    int ref_count;
    uint64_t buffer[0];
} JSSABHeader;

static JSClassID jsWorkerClassId;
static JSContext *(*jsWorkerNewContextFunction)(JSRuntime *runtime);

static int atomicAddInt(int *pointer, int v)
{
    return jspal_atomic_fetch_add_32((uint32_t *)pointer, v) + v;
}

/* shared array buffer allocator */
static void *jsSharedArrayBufferAllocate(void *opaque, size_t size)
{
    JSSABHeader *sab;
    sab = (JSSABHeader*)malloc(sizeof(JSSABHeader) + size);
    if (!sab)
        return NULL;
    sab->ref_count = 1;
    return sab->buffer;
}

static void jsSharedArrayBufferFree(void *opaque, void *pointer)
{
    JSSABHeader *sab;
    int ref_count;
    sab = (JSSABHeader *)((uint8_t *)pointer - sizeof(JSSABHeader));
    ref_count = atomicAddInt(&sab->ref_count, -1);
    assert(ref_count >= 0);
    if (ref_count == 0) {
        free(sab);
    }
}

static void jsSharedArrayBufferDuplicate(void *opaque, void *pointer)
{
    JSSABHeader *sab;
    sab = (JSSABHeader *)((uint8_t *)pointer - sizeof(JSSABHeader));
    atomicAddInt(&sab->ref_count, 1);
}

static JSWorkerMessagePipe *jsNewMessagePipe(JSRuntime *runtime)
{
    JSPal *pal = runtime->GetRuntimePal();
    JSWorkerMessagePipe *ps;

    ps = (JSWorkerMessagePipe*)malloc(sizeof(*ps));
    if (!ps)
        return NULL;
    if (jsWakerInitialize(&ps->waker)) {
        free(ps);
        return NULL;
    }
    ps->ref_count = 1;
    initializeListHead(&ps->msgQueue);
    pthread_mutex_init(&ps->mutex, NULL);
    return ps;
}

static JSWorkerMessagePipe *jsDuplicateMessagePipe(JSWorkerMessagePipe *ps)
{
    atomicAddInt(&ps->ref_count, 1);
    return ps;
}

static void jsFreeMessage(JSWorkerMessage *msg)
{
    size_t i;
    /* free the SAB */
    for(i = 0; i < msg->sharedArrayBufferTableLength; i++) {
        jsSharedArrayBufferFree(NULL, msg->sharedArrayBufferTable[i]);
    }
    free(msg->sharedArrayBufferTable);
    free(msg->data);
    free(msg);
}

static void jsFreeMessagePipe(JSRuntime *runtime, JSWorkerMessagePipe *ps)
{
    struct listHead *el, *el1;
    JSWorkerMessage *msg;
    JSPal* pal = runtime->GetRuntimePal();
    int ref_count;

    if (!ps)
        return;

    ref_count = atomicAddInt(&ps->ref_count, -1);
    assert(ref_count >= 0);
    if (ref_count == 0) {
        listForEachSafe(el, el1, &ps->msgQueue) {
            msg = listEntry(el, JSWorkerMessage, link);
            jsFreeMessage(msg);
        }
        pthread_mutex_destroy(&ps->mutex);
        jsWakerClose(&ps->waker);
        free(ps);
    }
}

static void jsFreePort(JSRuntime *runtime, JSWorkerMessageHandler *port)
{
    if (port) {
        jsFreeMessagePipe(runtime, port->recvPipe);
        runtime->FreeValue(port->onMessageFunction);
        if (port->link.prev)
            listDel(&port->link);
        runtime->Free(port);
    }
}

static void jsWorkerFinalizer(JSRuntime *runtime, JSValue value)
{
    JSWorkerData *worker = (JSWorkerData*)JS_GetOpaque(value, jsWorkerClassId);
    if (worker) {
        jsFreeMessagePipe(runtime, worker->recvPipe);
        jsFreeMessagePipe(runtime, worker->sendPipe);
        jsFreePort(runtime, worker->msgHandler);
        runtime->Free(worker);
    }
}

static void jsWorkerMark(JSRuntime *runtime, JSValueConst value,
                           JS_MarkFunc *markFunction)
{
    JSWorkerData *worker = (JSWorkerData*)JS_GetOpaque(value, jsWorkerClassId);
    if (worker) {
        JSWorkerMessageHandler *port = worker->msgHandler;
        if (port) {
            runtime->MarkValue(port->onMessageFunction, markFunction);
        }
    }
}

static JSClassDef jsWorkerClass = {
    "Worker",
    .finalizer = jsWorkerFinalizer,
    .gc_mark = jsWorkerMark,
};

static void *workerFunction(void *opaque)
{
    WorkerFuncArgs *arguments = (WorkerFuncArgs*)opaque;
    JSRuntime *runtime;
    JSThreadState *ts;
    JSContext *context;
    JSValue value;

    runtime = JS_NewRuntime();
    if (runtime == NULL) {
        fprintf(stderr, "JS_NewRuntime failure");
        exit(1);
    }
    runtime->SetStripInfo(arguments->stripFlags);
    jsStdInitializeHandlers(runtime);

    runtime->SetModuleLoaderFunc2(NULL, jsModuleLoader, jsModuleCheckAttributes, NULL);

    /* set the pipe to communicate with the parent */
    ts = (JSThreadState*)runtime->GetRuntimeOpaque();
    ts->recvPipe = arguments->recvPipe;
    ts->sendPipe = arguments->sendPipe;

    /* function pointer to avoid linking the whole JS_NewContext() if
       not needed */
    context = jsWorkerNewContextFunction(runtime);
    if (context == NULL) {
        fprintf(stderr, "JS_NewContext failure");
    }

    runtime->SetCanBlock(TRUE);

    jsStdAddHelpers(context, -1, NULL);

    value = context->LoadModule(arguments->basename, arguments->filename);
    free(arguments->filename);
    free(arguments->basename);
    free(arguments);
    value = jsStdAwait(context, value);
    if (JS_IsException(value))
        jsStdDumpError(context);
    context->FreeValue(value);

    jsStdLoop(context);

    JS_FreeContext(context);
    jsStdFreeHandlers(runtime);
    runtime->FreeRuntime();
    return NULL;
}

static JSValue jsWorkerConstructorInternal(JSContext *context, JSValueConst new_target,
                                       JSWorkerMessagePipe *recvPipe,
                                       JSWorkerMessagePipe *sendPipe)
{
    JSValue object = JS_UNDEFINED, prototype;
    JSWorkerData *s;

    /* create the object */
    if (JS_IsUndefined(new_target)) {
        prototype = context->GetClassProto(jsWorkerClassId);
    } else {
        prototype = context->GetPropertyStr(new_target, CSTR("prototype"));
        if (JS_IsException(prototype))
            goto fail;
    }
    object = context->NewObjectProtoClass(prototype, jsWorkerClassId);
    context->FreeValue(prototype);
    if (JS_IsException(object))
        goto fail;
    s = (JSWorkerData*)jsMallocz(context, sizeof(*s));
    if (!s)
        goto fail;
    s->recvPipe = jsDuplicateMessagePipe(recvPipe);
    s->sendPipe = jsDuplicateMessagePipe(sendPipe);

    JS_SetOpaque(object, s);
    return object;
 fail:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue jsWorkerConstructor(JSContext *context, JSValueConst new_target,
                              int argumentCount, JSValueConst *argumentValues)
{
    JSRuntime *runtime = context->GetRuntime();
    JSPal *pal = runtime->GetRuntimePal();
    WorkerFuncArgs *arguments = NULL;
    pthread_t tid;
    pthread_attr_t attribute;
    JSValue object = JS_UNDEFINED;
    int returnValue;
    const char *filename = NULL, *basename;
    JSAtom basenameAtom;

    /* XXX: in order to avoid problems with resource liberation, we
       don't support creating workers inside workers */
    if (!isMainThread(runtime))
        return context->ThrowTypeError("cannot create a worker inside a worker");

    /* base name, assuming the calling function is a normal JS
       function */
    basenameAtom = context->GetScriptOrModuleName(1);
    if (basenameAtom == JS_ATOM_NULL) {
        return context->ThrowTypeError("could not determine calling script or module name");
    }
    basename = context->AtomToCString(basenameAtom);
    context->FreeAtom(basenameAtom);
    if (!basename)
        goto fail;

    /* module name */
    filename = context->ToCString(argumentValues[0]);
    if (!filename)
        goto fail;

    arguments = (WorkerFuncArgs*)malloc(sizeof(*arguments));
    if (!arguments)
        goto oomFail;
    memset(arguments, 0, sizeof(*arguments));
    arguments->filename = strdup(filename);
    arguments->basename = strdup(basename);

    /* ports */
    arguments->recvPipe = jsNewMessagePipe(runtime);
    if (!arguments->recvPipe)
        goto oomFail;
    arguments->sendPipe = jsNewMessagePipe(runtime);
    if (!arguments->sendPipe)
        goto oomFail;

    arguments->stripFlags = runtime->GetStripInfo();
    
    object = jsWorkerConstructorInternal(context, new_target,
                                  arguments->sendPipe, arguments->recvPipe);
    if (JS_IsException(object))
        goto fail;

    pthread_attr_init(&attribute);
    returnValue = pthread_create(&tid, &attribute, workerFunction, arguments);
    if (returnValue != 0) {
        context->ThrowTypeError("could not create worker");
        goto fail;
    }
    /* no join at the end */
    pthread_detach(&tid);

    context->FreeCString(basename);
    context->FreeCString(filename);
    return object;
 oomFail:
    context->ThrowOutOfMemory();
 fail:
    context->FreeCString(basename);
    context->FreeCString(filename);
    if (arguments) {
        free(arguments->filename);
        free(arguments->basename);
        jsFreeMessagePipe(runtime, arguments->recvPipe);
        jsFreeMessagePipe(runtime, arguments->sendPipe);
        free(arguments);
    }
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue js_worker_postMessage(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSWorkerData *worker = (JSWorkerData*)context->GetOpaque2(thisValue, jsWorkerClassId);
    JSPal *pal = context->GetRuntime()->GetRuntimePal();
    JSWorkerMessagePipe *ps;
    size_t data_len, sharedArrayBufferTableLength, i;
    uint8_t *data;
    JSWorkerMessage *msg;
    uint8_t **sharedArrayBufferTable;

    if (!worker)
        return JS_EXCEPTION;

    data = context->WriteObject2(&data_len, argumentValues[0],
                           JS_WRITE_OBJ_SAB | JS_WRITE_OBJ_REFERENCE,
                           &sharedArrayBufferTable, &sharedArrayBufferTableLength);
    if (!data)
        return JS_EXCEPTION;

    msg = (JSWorkerMessage*)malloc(sizeof(*msg));
    if (!msg)
        goto fail;
    msg->data = NULL;
    msg->sharedArrayBufferTable = NULL;

    /* must reallocate because the allocator may be different */
    msg->data = (uint8_t*)malloc(data_len);
    if (!msg->data)
        goto fail;
    memcpy(msg->data, data, data_len);
    msg->data_len = data_len;

    if (sharedArrayBufferTableLength > 0) {
        msg->sharedArrayBufferTable = (uint8_t**)malloc(sizeof(msg->sharedArrayBufferTable[0]) * sharedArrayBufferTableLength);
        if (!msg->sharedArrayBufferTable)
            goto fail;
        memcpy(msg->sharedArrayBufferTable, sharedArrayBufferTable, sizeof(msg->sharedArrayBufferTable[0]) * sharedArrayBufferTableLength);
    }
    msg->sharedArrayBufferTableLength = sharedArrayBufferTableLength;

    jsFree(context, data);
    jsFree(context, sharedArrayBufferTable);

    /* increment the SAB reference counts */
    for(i = 0; i < msg->sharedArrayBufferTableLength; i++) {
        jsSharedArrayBufferDuplicate(NULL, msg->sharedArrayBufferTable[i]);
    }

    ps = worker->sendPipe;
    pthread_mutex_lock(&ps->mutex);
    /* indicate that data is present */
    if (listEmpty(&ps->msgQueue))
        jsWakerSignal(&ps->waker);
    listAddTail(&msg->link, &ps->msgQueue);
    pthread_mutex_unlock(&ps->mutex);
    return JS_UNDEFINED;
 fail:
    if (msg) {
        free(msg->data);
        free(msg->sharedArrayBufferTable);
        free(msg);
    }
    jsFree(context, data);
    jsFree(context, sharedArrayBufferTable);
    return JS_EXCEPTION;

}

static JSValue jsWorkerSetOnmessage(JSContext *context, JSValueConst thisValue,
                                   JSValueConst func)
{
    JSRuntime *runtime = context->GetRuntime();
    JSThreadState *ts = (JSThreadState*)runtime->GetRuntimeOpaque();
    JSWorkerData *worker = (JSWorkerData*)context->GetOpaque2(thisValue, jsWorkerClassId);
    JSWorkerMessageHandler *port;

    if (!worker)
        return JS_EXCEPTION;

    port = worker->msgHandler;
    if (JS_IsNull(func)) {
        if (port) {
            jsFreePort(runtime, port);
            worker->msgHandler = NULL;
        }
    } else {
        if (!JS_IsFunction(context, func))
            return context->ThrowTypeError("not a function");
        if (!port) {
            port = (JSWorkerMessageHandler*)jsMallocz(context, sizeof(*port));
            if (!port)
                return JS_EXCEPTION;
            port->recvPipe = jsDuplicateMessagePipe(worker->recvPipe);
            port->onMessageFunction = JS_NULL;
            listAddTail(&port->link, &ts->portList);
            worker->msgHandler = port;
        }
        context->FreeValue(port->onMessageFunction);
        port->onMessageFunction = context->DupValue(func);
    }
    return JS_UNDEFINED;
}

static JSValue jsWorkerGetOnmessage(JSContext *context, JSValueConst thisValue)
{
    JSWorkerData *worker = (JSWorkerData*)context->GetOpaque2(thisValue, jsWorkerClassId);
    JSWorkerMessageHandler *port;
    if (!worker)
        return JS_EXCEPTION;
    port = worker->msgHandler;
    if (port) {
        return context->DupValue(port->onMessageFunction);
    } else {
        return JS_NULL;
    }
}

static const JSCFunctionListEntry jsWorkerPrototypeFunctions[] = {
    JS_CFUNC_DEF("postMessage", 1, js_worker_postMessage ),
    JS_CGETSET_DEF("onmessage", jsWorkerGetOnmessage, jsWorkerSetOnmessage ),
};

#endif /* USE_WORKER */

void jsStdSetWorkerNewContextFunction(JSContext *(*func)(JSRuntime *runtime))
{
#ifdef USE_WORKER
    jsWorkerNewContextFunction = func;
#endif
}

#if defined(_WIN32)
#define OS_PLATFORM "win32"
#elif defined(__APPLE__)
#define OS_PLATFORM "darwin"
#elif defined(__EMSCRIPTEN__)
#define OS_PLATFORM "js"
#else
#define OS_PLATFORM "linux"
#endif

#define OS_FLAG(x) JS_PROP_INT32_DEF(#x, x, JS_PROP_CONFIGURABLE )

static const JSCFunctionListEntry jsOsFunctions[] = {
    JS_CFUNC_DEF("open", 2, jsOsOpen ),
    OS_FLAG(O_RDONLY),
    OS_FLAG(O_WRONLY),
    OS_FLAG(O_RDWR),
    OS_FLAG(O_APPEND),
    OS_FLAG(O_CREAT),
    OS_FLAG(O_EXCL),
    OS_FLAG(O_TRUNC),
#if defined(_WIN32)
    OS_FLAG(O_BINARY),
    OS_FLAG(O_TEXT),
#endif
    JS_CFUNC_DEF("close", 1, jsOsClose ),
    JS_CFUNC_DEF("seek", 3, jsOsSeek ),
    JS_CFUNC_MAGIC_DEF("read", 4, jsOsReadWrite, 0 ),
    JS_CFUNC_MAGIC_DEF("write", 4, jsOsReadWrite, 1 ),
    JS_CFUNC_DEF("isatty", 1, jsOsIsatty ),
    JS_CFUNC_DEF("ttyGetWinSize", 1, js_os_ttyGetWinSize ),
    JS_CFUNC_DEF("ttySetRaw", 1, js_os_ttySetRaw ),
    JS_CFUNC_DEF("remove", 1, jsOsRemove ),
    JS_CFUNC_DEF("rename", 2, jsOsRename ),
    JS_CFUNC_MAGIC_DEF("setReadHandler", 2, js_os_setReadHandler, 0 ),
    JS_CFUNC_MAGIC_DEF("setWriteHandler", 2, js_os_setReadHandler, 1 ),
    JS_CFUNC_DEF("signal", 2, jsOsSignal ),
    OS_FLAG(SIGINT),
    OS_FLAG(SIGABRT),
    OS_FLAG(SIGFPE),
    OS_FLAG(SIGILL),
    OS_FLAG(SIGSEGV),
    OS_FLAG(SIGTERM),
#if !defined(_WIN32)
    OS_FLAG(SIGQUIT),
    OS_FLAG(SIGPIPE),
    OS_FLAG(SIGALRM),
    OS_FLAG(SIGUSR1),
    OS_FLAG(SIGUSR2),
    OS_FLAG(SIGCHLD),
    OS_FLAG(SIGCONT),
    OS_FLAG(SIGSTOP),
    OS_FLAG(SIGTSTP),
    OS_FLAG(SIGTTIN),
    OS_FLAG(SIGTTOU),
#endif
    JS_CFUNC_DEF("now", 0, jsOsNow ),
    JS_CFUNC_DEF("setTimeout", 2, js_os_setTimeout ),
    JS_CFUNC_DEF("clearTimeout", 1, js_os_clearTimeout ),
    JS_CFUNC_DEF("sleepAsync", 1, js_os_sleepAsync ),
    JS_PROP_STRING_DEF("platform", OS_PLATFORM, 0 ),
    JS_CFUNC_DEF("getcwd", 0, jsOsGetcwd ),
    JS_CFUNC_DEF("chdir", 1, jsOsChdir ),
    JS_CFUNC_DEF("mkdir", 1, jsOsMkdir ),
    JS_CFUNC_DEF("readdir", 1, jsOsReaddir ),
    /* st_mode constants */
    OS_FLAG(S_IFMT),
    OS_FLAG(S_IFIFO),
    OS_FLAG(S_IFCHR),
    OS_FLAG(S_IFDIR),
    OS_FLAG(S_IFBLK),
    OS_FLAG(S_IFREG),
#if !defined(_WIN32)
    OS_FLAG(S_IFSOCK),
    OS_FLAG(S_IFLNK),
    OS_FLAG(S_ISGID),
    OS_FLAG(S_ISUID),
#endif
    JS_CFUNC_MAGIC_DEF("stat", 1, jsOsStat, 0 ),
    JS_CFUNC_DEF("utimes", 3, jsOsUtimes ),
    JS_CFUNC_DEF("sleep", 1, jsOsSleep ),
    JS_CFUNC_DEF("realpath", 1, jsOsRealpath ),
#if !defined(_WIN32)
    JS_CFUNC_MAGIC_DEF("lstat", 1, jsOsStat, 1 ),
    JS_CFUNC_DEF("symlink", 2, jsOsSymlink ),
    JS_CFUNC_DEF("readlink", 1, jsOsReadlink ),
#endif
    JS_CFUNC_DEF("exec", 1, jsOsExec ),
#if !defined(_WIN32)
    JS_CFUNC_DEF("getpid", 0, jsOsGetpid ),
#endif
    JS_CFUNC_DEF("waitpid", 2, jsOsWaitpid ),
    JS_PROP_INT32_DEF("WNOHANG", JS_LIBC_WNOHANG, JS_PROP_CONFIGURABLE ),
#if !defined(_WIN32)
    JS_CFUNC_DEF("pipe", 0, jsOsPipe ),
#endif
    JS_CFUNC_DEF("kill", 2, jsOsKill ),
#if !defined(_WIN32)
    JS_CFUNC_DEF("dup", 1, jsOsDuplicate ),
    JS_CFUNC_DEF("dup2", 2, jsOsDup2 ),
#endif
};

static int jsOsInitialize(JSContext *context, JSModuleDef *m)
{
    osPollFunction = jsOsPoll;

#ifdef USE_WORKER
    {
        JSRuntime *runtime = context->GetRuntime();
        JSThreadState *ts = (JSThreadState*)runtime->GetRuntimeOpaque();
        JSValue prototype, object;
        /* Worker class */
        JS_NewClassID(&jsWorkerClassId, runtime->GetRuntimePal());
        context->GetRuntime()->NewClass(jsWorkerClassId, &jsWorkerClass);
        prototype = context->NewObject();
        context->SetPropertyFunctionList(prototype, jsWorkerPrototypeFunctions, countof(jsWorkerPrototypeFunctions));

        object = context->NewCFunction2(jsWorkerConstructor, CSTR("Worker"), 1,
                               JS_CFUNC_constructor, 0);
        context->SetConstructor(object, prototype);

        context->SetClassProto(jsWorkerClassId, prototype);

        /* set 'Worker.parent' if necessary */
        if (ts->recvPipe && ts->sendPipe) {
            context->DefinePropertyValueStr(object, CSTR("parent"),
                                      jsWorkerConstructorInternal(context, JS_UNDEFINED, ts->recvPipe, ts->sendPipe),
                                      JS_PROP_C_W_E);
        }

        context->SetModuleExport(m, CSTR("Worker"), object);
    }
#endif /* USE_WORKER */

    return context->SetModuleExportList(m, jsOsFunctions,
                                  countof(jsOsFunctions));
}

JSModuleDef *jsInitializeModuleOs(JSContext *context, const char *module_name)
{
    JSModuleDef *m;
    m = context->NewCModule(CString::FromNul(module_name, CSTRING_MAX_LEN), jsOsInitialize);
    if (!m)
        return NULL;
    context->AddModuleExportList(m, jsOsFunctions, countof(jsOsFunctions));
#ifdef USE_WORKER
    context->AddModuleExport(m, CSTR("Worker"));
#endif
    return m;
}

/**********************************************************/

static JSValue jsPrint(JSContext *context, JSValueConst thisValue,
                        int argumentCount, JSValueConst *argumentValues)
{
    int i;
    JSValueConst v;
    
    for(i = 0; i < argumentCount; i++) {
        if (i != 0)
            putchar(' ');
        v = argumentValues[i];
        if (JS_IsString(v)) {
            const char *str;
            size_t length;
            str = context->ToCStringLen(&length, v);
            if (!str)
                return JS_EXCEPTION;
            fwrite(str, 1, length, stdout);
            context->FreeCString(str);
        } else {
            context->PrintValue(jsPrintValueWrite, stdout, v, NULL);
        }
    }
    putchar('\n');
    return JS_UNDEFINED;
}

static JSValue jsConsoleLog(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues)
{
    JSValue returnValue;
    returnValue = jsPrint(context, thisValue, argumentCount, argumentValues);
    fflush(stdout);
    return returnValue;
}

void jsStdAddHelpers(JSContext *context, int argumentCount, char **argumentValues)
{
    JSValue globalObject, console, arguments, performance;
    int i;

    /* XXX: should these global definitions be enumerable? */
    globalObject = JS_GetGlobalObject(context);

    console = context->NewObject();
    context->SetPropertyStr(console, CSTR("log"),
                      context->NewCFunction(jsConsoleLog, CSTR("log"), 1));
    context->SetPropertyStr(globalObject, CSTR("console"), console);

    performance = context->NewObject();
    context->SetPropertyStr(performance, CSTR("now"),
                      context->NewCFunction(jsOsNow, CSTR("now"), 0));
    context->SetPropertyStr(globalObject, CSTR("performance"), performance);

    /* same methods as the mozilla JS shell */
    if (argumentCount >= 0) {
        arguments = context->NewArray();
        for(i = 0; i < argumentCount; i++) {
            context->SetPropertyUint32(arguments, i, context->NewString(CString::FromNul(argumentValues[i], CSTRING_MAX_LEN)));
        }
        context->SetPropertyStr(globalObject, CSTR("scriptArgs"), arguments);
    }

    context->SetPropertyStr(globalObject, CSTR("print"),
                      context->NewCFunction(jsPrint, CSTR("print"), 1));
    context->SetPropertyStr(globalObject, CSTR("__loadScript"),
                      context->NewCFunction(js_loadScript, CSTR("__loadScript"), 1));

    context->FreeValue(globalObject);
}

static void jsStdAtomicsWaker(JSRuntime *runtime, void *opaque)
{
    JSThreadState *ts = (JSThreadState*)runtime->GetRuntimeOpaque();
    if (ts) {
        jsWakerSignal(&ts->atomicsAsyncWaker);
    }
}

void jsStdInitializeHandlers(JSRuntime *runtime)
{
    JSThreadState *ts;

    ts = (JSThreadState*)malloc(sizeof(*ts));
    if (!ts) {
        fprintf(stderr, "Could not allocate memory for the worker");
        exit(1);
    }
    memset(ts, 0, sizeof(*ts));
    initializeListHead(&ts->osRwHandlers);
    initializeListHead(&ts->osSignalHandlers);
    initializeListHead(&ts->osTimers);
    initializeListHead(&ts->portList);
    initializeListHead(&ts->rejectedPromiseList);
    ts->nextTimerId = 1;

    if (jsWakerInitialize(&ts->atomicsAsyncWaker)) {
        fprintf(stderr, "Could not create atomics_async_waker\n");
        exit(1);
    }
    /* Note: could be done once */
    runtime->AtomicsSetAsyncWaker(jsStdAtomicsWaker, NULL);
    
    runtime->SetRuntimeOpaque(ts);

#ifdef USE_WORKER
    /* set the SharedArrayBuffer memory handlers */
    {
        JSSharedArrayBufferFunctions frame;
        memset(&frame, 0, sizeof(frame));
        frame.sharedArrayBufferAllocate = jsSharedArrayBufferAllocate;
        frame.sharedArrayBufferFree = jsSharedArrayBufferFree;
        frame.sharedArrayBufferDuplicate = jsSharedArrayBufferDuplicate;
        runtime->SetSharedArrayBufferFunctions(&frame);
    }
#endif
}

void jsStdFreeHandlers(JSRuntime *runtime)
{
    JSThreadState *ts = (JSThreadState*)runtime->GetRuntimeOpaque();
    struct listHead *el, *el1;

    listForEachSafe(el, el1, &ts->osRwHandlers) {
        JSOSRWHandler *rh = listEntry(el, JSOSRWHandler, link);
        freeRwHandler(runtime, rh);
    }

    listForEachSafe(el, el1, &ts->osSignalHandlers) {
        JSOSSignalHandler *shape = listEntry(el, JSOSSignalHandler, link);
        freeShape(runtime, shape);
    }

    listForEachSafe(el, el1, &ts->osTimers) {
        JSOSTimer *th = listEntry(el, JSOSTimer, link);
        freeTimer(runtime, th);
    }

    listForEachSafe(el, el1, &ts->rejectedPromiseList) {
        JSRejectedPromiseEntry *rp = listEntry(el, JSRejectedPromiseEntry, link);
        runtime->FreeValue(rp->promise);
        runtime->FreeValue(rp->reason);
        free(rp);
    }

#ifdef USE_WORKER
    jsFreeMessagePipe(runtime, ts->recvPipe);
    jsFreeMessagePipe(runtime, ts->sendPipe);

    listForEachSafe(el, el1, &ts->portList) {
        JSWorkerMessageHandler *port = listEntry(el, JSWorkerMessageHandler, link);
        /* unlink the message ports. They are freed by the Worker object */
        port->link.prev = NULL;
        port->link.next = NULL;
    }
#endif

    jsWakerClose(&ts->atomicsAsyncWaker);
    
#if !defined(_WIN32)
    free(ts->pollFds);
#endif

    free(ts);
    runtime->SetRuntimeOpaque(NULL); /* fail safe */
}

static void jsStdDumpError1(JSContext *context, JSValueConst exceptionValue)
{
    context->PrintValue(jsPrintValueWrite, stderr, exceptionValue, NULL);
    fputc('\n', stderr);
}

void jsStdDumpError(JSContext *context)
{
    JSValue exceptionValue;

    exceptionValue = context->GetException();
    jsStdDumpError1(context, exceptionValue);
    context->FreeValue(exceptionValue);
}

static JSRejectedPromiseEntry *findRejectedPromise(JSContext *context, JSThreadState *ts,
                                                     JSValueConst promise)
{
    struct listHead *el;

    listForEach(el, &ts->rejectedPromiseList) {
        JSRejectedPromiseEntry *rp = listEntry(el, JSRejectedPromiseEntry, link);
        if (context->SameValue(rp->promise, promise))
            return rp;
    }
    return NULL;
}

void jsStdPromiseRejectionTracker(JSContext *context, JSValueConst promise,
                                      JSValueConst reason,
                                      BOOL isHandled, void *opaque)
{
    JSRuntime *runtime = context->GetRuntime();
    JSThreadState *ts = (JSThreadState*)runtime->GetRuntimeOpaque();
    JSRejectedPromiseEntry *rp;

    if (!isHandled) {
        /* add a new entry if needed */
        rp = findRejectedPromise(context, ts, promise);
        if (!rp) {
            rp = (JSRejectedPromiseEntry*)malloc(sizeof(*rp));
            if (rp) {
                rp->promise = context->DupValue(promise);
                rp->reason = context->DupValue(reason);
                listAddTail(&rp->link, &ts->rejectedPromiseList);
            }
        }
    } else {
        /* the rejection is handled, so the entry can be removed if present */
        rp = findRejectedPromise(context, ts, promise);
        if (rp) {
            context->FreeValue(rp->promise);
            context->FreeValue(rp->reason);
            listDel(&rp->link);
            free(rp);
        }
    }
}

/* check if there are pending promise rejections. It must be done
   asynchrously in case a rejected promise is handled later. Currently
   we do it once the application is about to sleep. It could be done
   more often if needed. */
static void jsStdPromiseRejectionCheck(JSContext *context)
{
    JSRuntime *runtime = context->GetRuntime();
    JSThreadState *ts = (JSThreadState*)runtime->GetRuntimeOpaque();
    struct listHead *el;

    if (unlikely(!listEmpty(&ts->rejectedPromiseList))) {
        listForEach(el, &ts->rejectedPromiseList) {
            JSRejectedPromiseEntry *rp = listEntry(el, JSRejectedPromiseEntry, link);
            fprintf(stderr, "Possibly unhandled promise rejection: ");
            jsStdDumpError1(context, rp->reason);
        }
        exit(1);
    }
}

/* main loop which calls the user JS callbacks */
void jsStdLoop(JSContext *context)
{
    int error;

    for(;;) {
        /* execute the pending jobs */
        for(;;) {
            error = context->GetRuntime()->ExecutePendingJob(NULL);
            if (error <= 0) {
                if (error < 0)
                    jsStdDumpError(context);
                break;
            }
        }

        jsStdPromiseRejectionCheck(context);
        
        if (!osPollFunction || osPollFunction(context))
            break;
    }
}

/* Wait for a promise and execute pending jobs while waiting for
   it. Return the promise result or JS_EXCEPTION in case of promise
   rejection. */
JSValue jsStdAwait(JSContext *context, JSValue object)
{
    JSValue returnValue;
    int state;

    for(;;) {
        state = context->PromiseState(object);
        if (state == JS_PROMISE_FULFILLED) {
            returnValue = context->PromiseResult(object);
            context->FreeValue(object);
            break;
        } else if (state == JS_PROMISE_REJECTED) {
            returnValue = context->Throw(context->PromiseResult(object));
            context->FreeValue(object);
            break;
        } else if (state == JS_PROMISE_PENDING) {
            int error;
            error = context->GetRuntime()->ExecutePendingJob(NULL);
            if (error < 0) {
                jsStdDumpError(context);
            }
            if (error == 0) {
                jsStdPromiseRejectionCheck(context);

                if (osPollFunction)
                    osPollFunction(context);
            }
        } else {
            /* not a promise */
            returnValue = object;
            break;
        }
    }
    return returnValue;
}

void jsStdEvalBinary(JSContext *context, const uint8_t *buffer, size_t bufferLength,
                        int loadOnly)
{
    JSValue object, value;
    object = context->ReadObject(buffer, bufferLength, JS_READ_OBJ_BYTECODE);
    if (JS_IsException(object))
        goto exception;
    if (loadOnly) {
        if (object.tag() == JS_TAG_MODULE) {
            jsModuleSetImportMeta(context, object, FALSE, FALSE);
        }
        context->FreeValue(object);
    } else {
        if (object.tag() == JS_TAG_MODULE) {
            if (context->ResolveModule(object) < 0) {
                context->FreeValue(object);
                goto exception;
            }
            jsModuleSetImportMeta(context, object, FALSE, TRUE);
            value = context->EvalFunction(object);
            value = jsStdAwait(context, value);
        } else {
            value = context->EvalFunction(object);
        }
        if (JS_IsException(value)) {
        exception:
            jsStdDumpError(context);
            exit(1);
        }
        context->FreeValue(value);
    }
}

void jsStdEvalBinaryDataModule(JSContext *context,
                                    const uint8_t *buffer, size_t bufferLength,
                                    const char *module_name)
{
    JSValue object;
    JSModuleDef *m;
    
    object = context->ReadObject(buffer, bufferLength, 0);
    if (JS_IsException(object))
        goto exception;
    m = createDataModule(context, module_name, object);
    if (!m) {
    exception:
        jsStdDumpError(context);
        exit(1);
    }
}

