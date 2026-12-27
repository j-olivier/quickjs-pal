/*
 * ECMA Test 262 Runner for QuickJS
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
#include <ctype.h>
#if !defined(_MSC_VER)
#include <unistd.h>
#endif
#include <errno.h>
#include <time.h>
#if !defined(_MSC_VER)
#include <dirent.h>
#include <ftw.h>
#endif
#ifdef _WIN32
#include <windows.h>
#if defined(_MSC_VER)
/* provide POSIX emulation for MSVC */
#include "libc/win32-compat.h"
#endif
#endif

#include "util/cutils.h"
#include "util/list.h"
#include "libc/libc.h"
#define JS_HOST_BUILD
#include "internal.h"
#include "pal/overrides.h"
#include "zip.h"

#define CMD_NAME "run-test262"

/* cap memory: some tests build a huge string to force an out-of-memory error.
   without a cap this can take very long on 64-bit systems and slow the tests down. */
#define TEST262_MEMORY_LIMIT ((size_t)256 << 20) /* 256 MiB */

/* must match the native thread stack size set via pthread_attr_setstacksize()
   below, so the JS call stack can recurse as deep as some test262 tests
   expect. */
#define TEST262_STACK_SIZE (2 << 20) /* 2 MiB, glibc default */

/* used when "-z" asks to read tests & harness from "<dir>.zip" instead of
   from the directory "<dir>" */
static ZipArchive testZip, harnessZip;
BOOL useZip = FALSE;

typedef struct namelistT {
    char **array;
    int count;
    int size;
} namelistT;

/* per execution thread context */
typedef struct {
    pthread_mutex_t agentMutex;
    pthread_cond_t agentCondition;
    /* list of Test262Agent.link */
    struct listHead agentList;

    pthread_mutex_t reportMutex;
    /* list of AgentReport.link */
    struct listHead reportList;

    int asyncDone;
} ThreadLocalStorage;

typedef struct {
    struct listHead link;
    ThreadLocalStorage *tls;
    pthread_t tid;
    char *script;
    JSValue broadcastFunction;
    BOOL broadcastPending;
    JSValue broadcastSharedArrayBuffer; /* in the main context */
    uint8_t *broadcastSharedArrayBufferBuffer;
    size_t broadcastSharedArrayBufferSize;
    int32_t broadcastValue;
} Test262Agent;

typedef struct {
    struct listHead link;
    char *str;
} AgentReport;

namelistT testList;
namelistT excludeList;
namelistT excludeDirectoryList;
namelistT errorList;
pthread_mutex_t errorListMutex;

/* Separate JSRuntime/JSPal for jspal_mutex_*(), apart from the test runtime. */
JSRuntime *palRuntime;
JSPal* pal;

int nthreads;
pthread_t progressThread;
BOOL progressExitRequest;
pthread_cond_t progressCondition;
pthread_mutex_t progressMutex;

FILE *outfile;
enum testModeT {
    TEST_DEFAULT_NOSTRICT, /* run tests as nostrict unless test is flagged as strictonly */
    TEST_DEFAULT_STRICT,   /* run tests as strict unless test is flagged as nostrict */
    TEST_NOSTRICT,         /* run tests as nostrict, skip strictonly tests */
    TEST_STRICT,           /* run tests as strict, skip nostrict tests */
    TEST_ALL,              /* run tests in both strict and nostrict, unless restricted by spec */
} testMode = TEST_DEFAULT_NOSTRICT;
int compact;
int showTimings;
int skipAsync;
int skipModule;
int new_style;
int dumpMemory;
int statsCount;
JSMemoryUsage statsAll, statsAvg, statsMinimum, statsMaximum;
char *statsMinimumFilename;
char *statsMaximumFilename;
pthread_mutex_t statsMutex;
int verbose;
char *harnessDirectory;
char *testDirectory;
char *harnessExclude;
char *harnessFeatures;
char *harnessSkipFeatures;
int *harnessSkipFeaturesCount;
char *errorFilename;
char *errorFile;
char *reportFilename;
int updateErrors;
int slowTestThreshold;
int start_index, stopIndex;
int testExcluded;
_Atomic int testCount, testFailed, testSkipped;
_Atomic int newErrors, changedErrors, fixedErrors;

void warning(const char *, ...) __attribute__((__format__(__printf__, 1, 2)));
void fatal(int, const char *, ...) __attribute__((__format__(__printf__, 2, 3)));

void atomic_inc(volatile _Atomic int *p)
{
    jspal_atomic_fetch_add_32((uint32_t*)p, 1);
}

#if defined(_WIN32)
static int cpuCount(void)
{
    DWORD_PTR procmask, sysmask;
    long count;
    int i;

    count = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &procmask, &sysmask))
        for (i = 0; i < 8 * sizeof(procmask); i++)
            count += 1 & (procmask >> i);
    return count;
}
#elif defined(__linux__)
/* return the number of available physical cores or -1 if not available */
static int getCpuInfoPhysicalCores(void)
{
    FILE *f;
    int countCores, physicalId;
    char line[1024], *p;
    char *field, *value;
    int length;
    
    f = fopen("/proc/cpuinfo", "rb");
    if (!f)
        return -1;
    countCores = 0;
    physicalId = -1;
    for(;;) {
        if (fgets(line, sizeof(line), f) == NULL)
            break;
        length = strlen(line);
        while (length > 0 && isspace(line[length - 1]))
            length--;
        line[length] = '\0';
        field = line;
        p = line;
        if (*p == '#')
            continue;
        while (*p != ':' && *p != '\0')
            p++;
        if (*p == '\0')
            continue;
        *p = '\0';
        p++;
        while (isspace(*p))
            p++;
        value = p;
        
        length = strlen(field);
        while (length > 0 && isspace(field[length - 1]))
            length--;
        field[length] = '\0';

        //        printf("'%s' '%s'\n", field, value);
        if (!strcmp(field, "cpu cores")) {
            if (countCores == 0) {
                countCores = strtol(value, NULL, 0);
            }
        } else if (!strcmp(field, "physical id")) {
            physicalId = maximumInt(physicalId, strtol(value, NULL, 0));
        }
    }
    fclose(f);
    //    printf("nb_cores=%d physical_id=%d\n", nb_cores, physical_id);
    if (countCores <= 0 || physicalId < 0)
        return -1;
    return countCores * (physicalId + 1);
}

static int cpuCount(void)
{
    int n = getCpuInfoPhysicalCores();
    if (n <= 0)
        n = 1;
    return n;
}
#else /* __linux__ */
static int cpuCount(void)
{
    return sysconf(_SC_NPROCESSORS_ONLN);
}
#endif /* !__linux__ */

static void initializeThreadLocalStorage(ThreadLocalStorage *tls)
{
    memset(tls, 0, sizeof(*tls));
    pthread_mutex_init(&tls->agentMutex, NULL);
    pthread_cond_init(&tls->agentCondition, NULL);
    initializeListHead(&tls->agentList);

    pthread_mutex_init(&tls->reportMutex, NULL);
    initializeListHead(&tls->reportList);
}

void warning(const char *format, ...)
{
    va_list ap;

    fflush(stdout);
    fprintf(stderr, "%s: ", CMD_NAME);
    va_start(ap, format);
    vfprintf(stderr, format, ap);
    va_end(ap);
    fputc('\n', stderr);
}

void fatal(int errcode, const char *format, ...)
{
    va_list ap;

    fflush(stdout);
    fprintf(stderr, "%s: ", CMD_NAME);
    va_start(ap, format);
    vfprintf(stderr, format, ap);
    va_end(ap);
    fputc('\n', stderr);

    exit(errcode);
}

void perrorExit(int errcode, const char *s)
{
    fflush(stdout);
    fprintf(stderr, "%s: ", CMD_NAME);
    perror(s);
    exit(errcode);
}

char *strdupLength(const char *str, int length)
{
    char *p = (char*)malloc(length + 1);
    memcpy(p, str, length);
    p[length] = '\0';
    return p;
}

static inline int stringEqual(const char *a, const char *b) {
    return !strcmp(a, b);
}

char *str_append(char **pp, const char *sep, const char *str) {
    char *result, *p;
    size_t length = 0;
    p = *pp;
    if (p) {
        length = strlen(p) + strlen(sep);
    }
    result = (char*)malloc(length + strlen(str) + 1);
    if (p) {
        strcpy(result, p);
        strcat(result, sep);
    }
    strcpy(result + length, str);
    free(p);
    return *pp = result;
}

char *stringStrip(char *p)
{
    size_t length = strlen(p);
    while (length > 0 && isspace((unsigned char)p[length - 1]))
        p[--length] = '\0';
    while (isspace((unsigned char)*p))
        p++;
    return p;
}

int hasPrefix(const char *str, const char *prefix)
{
    return !strncmp(str, prefix, strlen(prefix));
}

char *skipPrefix(const char *str, const char *prefix)
{
    int i;
    for (i = 0;; i++) {
        if (prefix[i] == '\0') {  /* skip the prefix */
            str += i;
            break;
        }
        if (str[i] != prefix[i])
            break;
    }
    return (char *)str;
}

char *getBasename(const char *filename)
{
    const char *p;

    p = strrchr(filename, '/');
    if (!p)
        return NULL;
    return strdupLength(filename, p - filename);
}

char *composePath(const char *path, const char *name)
{
    int pathLength, name_len;
    char *d, *q;

    if (!path || path[0] == '\0' || *name == '/') {
        d = strdup(name);
    } else {
        pathLength = strlen(path);
        name_len = strlen(name);
        d = (char*)malloc(pathLength + 1 + name_len + 1);
        if (d) {
            q = d;
            memcpy(q, path, pathLength);
            q += pathLength;
            if (path[pathLength - 1] != '/')
                *q++ = '/';
            memcpy(q, name, name_len + 1);
        }
    }
    return d;
}

int namelistCompare(const char *a, const char *b)
{
    /* compare strings in modified lexicographical order */
    for (;;) {
        int ca = (unsigned char)*a++;
        int cb = (unsigned char)*b++;
        if (isdigit(ca) && isdigit(cb)) {
            int na = ca - '0';
            int nb = cb - '0';
            while (isdigit(ca = (unsigned char)*a++))
                na = na * 10 + ca - '0';
            while (isdigit(cb = (unsigned char)*b++))
                nb = nb * 10 + cb - '0';
            if (na < nb)
                return -1;
            if (na > nb)
                return +1;
        }
        if (ca < cb)
            return -1;
        if (ca > cb)
            return +1;
        if (ca == '\0')
            return 0;
    }
}

int namelistCompareIndirect(const void *a, const void *b)
{
    return namelistCompare(*(const char **)a, *(const char **)b);
}

void namelistSort(namelistT *lp, BOOL removeDuplicates)
{
    int i, count;
    if (lp->count > 1) {
        qsort(lp->array, lp->count, sizeof(*lp->array), namelistCompareIndirect);
        /* remove duplicates */
        if (removeDuplicates) {
            for (count = i = 1; i < lp->count; i++) {
                if (namelistCompare(lp->array[count - 1], lp->array[i]) == 0) {
                    free(lp->array[i]);
                } else {
                    lp->array[count++] = lp->array[i];
                }
            }
            lp->count = count;
        }
    }
}

/* the list must be sorted */
int namelistFind(const namelistT *lp, const char *name)
{
    int a, b, m, cmp;

    for (a = 0, b = lp->count; a < b;) {
        m = a + (b - a) / 2;
        cmp = namelistCompare(lp->array[m], name);
        if (cmp < 0)
            a = m + 1;
        else if (cmp > 0)
            b = m;
        else
            return m;
    }
    return -1;
}

void namelistAdd(namelistT *lp, const char *base, const char *name)
{
    char *s;

    s = composePath(base, name);
    if (!s)
        goto fail;
    if (lp->count == lp->size) {
        size_t newsize = lp->size + (lp->size >> 1) + 4;
        char **a = (char**)realloc(lp->array, sizeof(lp->array[0]) * newsize);
        if (!a)
            goto fail;
        lp->array = a;
        lp->size = newsize;
    }
    lp->array[lp->count] = s;
    lp->count++;
    return;
fail:
    fatal(1, "allocation failure\n");
}

void namelistLoad(namelistT *lp, const char *filename)
{
    char buffer[1024];
    char *base_name;
    FILE *f;

    f = fopen(filename, "rb");
    if (!f) {
        perrorExit(1, filename);
    }
    base_name = getBasename(filename);

    while (fgets(buffer, sizeof(buffer), f) != NULL) {
        char *p = stringStrip(buffer);
        if (*p == '#' || *p == ';' || *p == '\0')
            continue;  /* line comment */

        namelistAdd(lp, base_name, p);
    }
    free(base_name);
    fclose(f);
}

void namelistAddFromErrorFile(namelistT *lp, const char *file)
{
    const char *p, *p0;
    char *pp;

    for (p = file; (p = strstr(p, ".js:")) != NULL; p++) {
        for (p0 = p; p0 > file && p0[-1] != '\n'; p0--)
            continue;
        pp = strdupLength(p0, p + 3 - p0);
        namelistAdd(lp, NULL, pp);
        free(pp);
    }
}

void namelistFree(namelistT *lp)
{
    while (lp->count > 0) {
        free(lp->array[--lp->count]);
    }
    free(lp->array);
    lp->array = NULL;
    lp->size = 0;
}

static int addTestFile(const char *filename, const struct stat *pointer, int flag)
{
    namelistT *lp = &testList;
    if (hasSuffix(filename, ".js") && !hasSuffix(filename, "_FIXTURE.js"))
        namelistAdd(lp, NULL, filename);
    return 0;
}

static void sortTests()
{
    namelistT *lp = &testList;
    int start = lp->count;
    qsort(lp->array + start, lp->count - start, sizeof(*lp->array),
          namelistCompareIndirect);
}

static void enumerateTests(const char *path)
{
    ftw(path, addTestFile, 100);
    sortTests();
}

static void jsPrintValueWrite(void *opaque, const char *buffer, size_t length)
{
    FILE *fo = (FILE*)opaque;
    fwrite(buffer, 1, length, fo);
}

static JSValue jsPrint(JSContext *context, JSValueConst thisValue,
                        int argumentCount, JSValueConst *argumentValues)
{
    ThreadLocalStorage *tls = (ThreadLocalStorage*)context->GetRuntime()->GetRuntimeOpaque();
    int i;
    JSValueConst v;
    
    for (i = 0; i < argumentCount; i++) {
        if (i != 0 && outfile)
            fputc(' ', outfile);
        v = argumentValues[i];
        if (JS_IsString(v)) {
            const char *str;
            size_t length;
            str = context->ToCStringLen(&length, v);
            if (!str)
                return JS_EXCEPTION;
            if (!strcmp(str, "Test262:AsyncTestComplete")) {
                tls->asyncDone++;
            } else if (strstart(str, "Test262:AsyncTestFailure", NULL)) {
                tls->asyncDone = 2; /* force an error */
            }
            if (outfile) {
                fwrite(str, 1, length, outfile);
            }
            context->FreeCString(str);
        } else {
            if (outfile) {
                context->PrintValue(jsPrintValueWrite, outfile, v, NULL);
            }
        }
    }
    if (outfile)
        fputc('\n', outfile);
    return JS_UNDEFINED;
}

static JSValue js_detachArrayBuffer(JSContext *context, JSValue thisValue,
                                    int argumentCount, JSValue *argumentValues)
{
    context->DetachArrayBuffer(argumentValues[0]);
    return JS_UNDEFINED;
}

static JSValue js_evalScript(JSContext *context, JSValue thisValue,
                             int argumentCount, JSValue *argumentValues)
{
    const char *str;
    size_t length;
    JSValue returnValue;
    str = context->ToCStringLen(&length, argumentValues[0]);
    if (!str)
        return JS_EXCEPTION;
    returnValue = context->Eval(str, length, "<evalScript>", JS_EVAL_TYPE_GLOBAL);
    context->FreeCString(str);
    return returnValue;
}

/* use JS_ToString() so that Test262Errors are correctly displayed */
static void jsDumpObject(JSContext *context, FILE *f, JSValueConst value)
{
    const char *str;

    str = context->ToCString(value);
    if (str) {
        fprintf(f, "%s\n", str);
        context->FreeCString(str);
    } else {
        fprintf(f, "[exception]\n");
    }
}

static void test262DumpError(JSContext *context)
{
    JSValue exceptionValue;

    exceptionValue = context->GetException();
    if (context->IsError(exceptionValue)) {
        context->PrintValue(jsPrintValueWrite, stderr, exceptionValue, NULL);
        fputc('\n', stderr);
    } else {
        jsDumpObject(context, stderr, exceptionValue);
    }
    context->FreeValue(exceptionValue);
}


static JSValue addHelpers1(JSContext *context);
static void addHelpers(JSContext *context);

static void *agentStart(void *argument)
{
    Test262Agent *agent = (Test262Agent*)argument;
    ThreadLocalStorage *tls = agent->tls;
    JSRuntime *runtime;
    JSContext *context;
    JSValue ret_val;
    int returnValue;
    int64_t delay;
    
    runtime = JS_NewRuntime();
    if (runtime && getenv("QJS_VMOPT")) runtime->vmOpt = atoi(getenv("QJS_VMOPT"));
    if (runtime && getenv("QJS_IRDUMP")) runtime->dumpIr = 1;
    if (runtime == NULL) {
        fatal(1, "JS_NewRuntime failure");
    }
    runtime->SetMemoryLimit(TEST262_MEMORY_LIMIT);
    runtime->SetRuntimeStack(NULL, TEST262_STACK_SIZE);
    runtime->SetRuntimeOpaque(tls);
    context = runtime->NewContext();
    if (context == NULL) {
        runtime->FreeRuntime();
        fatal(1, "JS_NewContext failure");
    }
    context->SetContextOpaque(agent);
    runtime->SetRuntimeInfo("agent");
    runtime->SetCanBlock(TRUE);

    addHelpers(context);
    ret_val = context->Eval(agent->script, strlen(agent->script),
                      "<evalScript>", JS_EVAL_TYPE_GLOBAL);
    free(agent->script);
    agent->script = NULL;
    if (JS_IsException(ret_val))
        test262DumpError(context);
    context->FreeValue(ret_val);

    for(;;) {
        returnValue = context->GetRuntime()->ExecutePendingJob(NULL);
        if (returnValue < 0) {
            test262DumpError(context);
            break;
        }
        delay = context->AtomicsPollWaiters();
        if (returnValue == 0) {
            if (JS_IsUndefined(agent->broadcastFunction)) {
                if (delay >= 0) {
                    /* don't exit if there are asynchronous waiters left */
                    continue;
                }
                break;
            } else {
                JSValue arguments[2];

                pthread_mutex_lock(&tls->agentMutex);
                while (!agent->broadcastPending) {
                    pthread_cond_wait(&tls->agentCondition, &tls->agentMutex);
                }

                agent->broadcastPending = FALSE;
                pthread_cond_signal(&tls->agentCondition);

                pthread_mutex_unlock(&tls->agentMutex);

                arguments[0] = context->NewArrayBuffer(agent->broadcastSharedArrayBufferBuffer,
                                            agent->broadcastSharedArrayBufferSize,
                                            NULL, NULL, TRUE);
                arguments[1] = context->NewInt32(agent->broadcastValue);
                ret_val = context->Call(agent->broadcastFunction, JS_UNDEFINED,
                                  2, (JSValueConst *)arguments);
                context->FreeValue(arguments[0]);
                context->FreeValue(arguments[1]);
                if (JS_IsException(ret_val))
                    test262DumpError(context);
                context->FreeValue(ret_val);
                context->FreeValue(agent->broadcastFunction);
                agent->broadcastFunction = JS_UNDEFINED;
            }
        }
    }
    context->FreeValue(agent->broadcastFunction);

    JS_FreeContext(context);
    runtime->FreeRuntime();
    return NULL;
}

static JSValue jsAgentStart(JSContext *context, JSValue thisValue,
                              int argumentCount, JSValue *argumentValues)
{
    ThreadLocalStorage *tls = (ThreadLocalStorage*)context->GetRuntime()->GetRuntimeOpaque();
    const char *script;
    Test262Agent *agent;
    pthread_attr_t attribute;

    if (context->GetContextOpaque() != NULL)
        return context->ThrowTypeError("cannot be called inside an agent");

    script = context->ToCString(argumentValues[0]);
    if (!script)
        return JS_EXCEPTION;
    agent = (Test262Agent*)malloc(sizeof(*agent));
    memset(agent, 0, sizeof(*agent));
    agent->tls = tls;
    agent->broadcastFunction = JS_UNDEFINED;
    agent->broadcastSharedArrayBuffer = JS_UNDEFINED;
    agent->script = strdup(script);
    context->FreeCString(script);
    listAddTail(&agent->link, &tls->agentList);
    pthread_attr_init(&attribute);
    // musl libc gives threads 80 kb stacks, much smaller than
    // JS_DEFAULT_STACK_SIZE (256 kb)
    pthread_attr_setstacksize(&attribute, TEST262_STACK_SIZE);
    pthread_create(&agent->tid, &attribute, agentStart, agent);
    pthread_attr_destroy(&attribute);
    return JS_UNDEFINED;
}

static void jsAgentFree(JSContext *context)
{
    ThreadLocalStorage *tls = (ThreadLocalStorage*)context->GetRuntime()->GetRuntimeOpaque();
    struct listHead *el, *el1;
    Test262Agent *agent;
    AgentReport *rep;

    listForEachSafe(el, el1, &tls->agentList) {
        agent = listEntry(el, Test262Agent, link);
        pthread_join(agent->tid, NULL);
        context->FreeValue(agent->broadcastSharedArrayBuffer);
        listDel(&agent->link);
        free(agent);
    }

    /* tls->report_list is scoped to this worker thread, not to the test
       file that just ran (it outlives this JSRuntime, unlike agent_list's
       Test262Agent entries which are only ever touched while their owning
       agent thread -- just joined above -- is alive). A test that throws
       or asserts before calling $262.agent.getReport() as many times as
       its agents called $262.agent.report() leaves reports here; without
       draining them, the next unrelated test file run on this same thread
       would silently consume this test's leftover report as its own
       first getReport() result instead of the one it actually expects,
       and if that next test's real report is what got shadowed, its own
       $262.agent.getReport() retry loop (atomicsHelper.js) spins forever
       sleeping 1ms at a time in jspal_cond_timedwait(), which looks like a
       hang. */
    listForEachSafe(el, el1, &tls->reportList) {
        rep = listEntry(el, AgentReport, link);
        listDel(&rep->link);
        free(rep->str);
        free(rep);
    }
}

static JSValue jsAgentLeaving(JSContext *context, JSValue thisValue,
                                int argumentCount, JSValue *argumentValues)
{
    Test262Agent *agent = (Test262Agent*)context->GetContextOpaque();
    if (!agent)
        return context->ThrowTypeError("must be called inside an agent");
    /* nothing to do */
    return JS_UNDEFINED;
}

static BOOL isBroadcastPending(ThreadLocalStorage *tls)
{
    struct listHead *el;
    Test262Agent *agent;
    listForEach(el, &tls->agentList) {
        agent = listEntry(el, Test262Agent, link);
        if (agent->broadcastPending)
            return TRUE;
    }
    return FALSE;
}

static JSValue jsAgentBroadcast(JSContext *context, JSValue thisValue,
                                  int argumentCount, JSValue *argumentValues)
{
    ThreadLocalStorage *tls = (ThreadLocalStorage*)context->GetRuntime()->GetRuntimeOpaque();
    JSValueConst sab = argumentValues[0];
    struct listHead *el;
    Test262Agent *agent;
    uint8_t *buffer;
    size_t buf_size;
    int32_t value;

    if (context->GetContextOpaque() != NULL)
        return context->ThrowTypeError("cannot be called inside an agent");

    buffer = context->GetArrayBuffer(&buf_size, sab);
    if (!buffer)
        return JS_EXCEPTION;
    if (context->ToInt32(&value, argumentValues[1]))
        return JS_EXCEPTION;

    /* broadcast the values and wait until all agents have started
       calling their callbacks */
    pthread_mutex_lock(&tls->agentMutex);
    listForEach(el, &tls->agentList) {
        agent = listEntry(el, Test262Agent, link);
        agent->broadcastPending = TRUE;
        /* the shared array buffer is used by the thread, so increment
           its refcount */
        agent->broadcastSharedArrayBuffer = context->DupValue(sab);
        agent->broadcastSharedArrayBufferBuffer = buffer;
        agent->broadcastSharedArrayBufferSize = buf_size;
        agent->broadcastValue = value;
    }
    pthread_cond_broadcast(&tls->agentCondition);

    while (isBroadcastPending(tls)) {
        pthread_cond_wait(&tls->agentCondition, &tls->agentMutex);
    }
    pthread_mutex_unlock(&tls->agentMutex);
    return JS_UNDEFINED;
}

static JSValue js_agent_receiveBroadcast(JSContext *context, JSValue thisValue,
                                         int argumentCount, JSValue *argumentValues)
{
    Test262Agent *agent = (Test262Agent*)context->GetContextOpaque();
    if (!agent)
        return context->ThrowTypeError("must be called inside an agent");
    if (!JS_IsFunction(context, argumentValues[0]))
        return context->ThrowTypeError("expecting function");
    context->FreeValue(agent->broadcastFunction);
    agent->broadcastFunction = context->DupValue(argumentValues[0]);
    return JS_UNDEFINED;
}

/* JSPal has no sleep; wait on a cond/mutex that is never signaled. */
static void palSleepMilliseconds(int64_t durationMilliseconds)
{
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    JSPalTime ts;

    pthread_mutex_init(&mutex, NULL);
    pthread_cond_init(&condition, NULL);
    pthread_mutex_lock(&mutex);
    jspal_get_time(pal, &ts);
    ts.tv_sec += durationMilliseconds / 1000;
    ts.tv_usec += (durationMilliseconds % 1000) * 1000;
    if (ts.tv_usec >= 1000000) {
        ts.tv_usec -= 1000000;
        ts.tv_sec++;
    }
    pthread_cond_timedwait( &condition, &mutex, &ts);
    pthread_mutex_unlock(&mutex);
    pthread_cond_destroy(&condition);
    pthread_mutex_destroy(&mutex);
}

static JSValue jsAgentSleep(JSContext *context, JSValue thisValue,
                              int argumentCount, JSValue *argumentValues)
{
    uint32_t duration;
    if (context->ToUint32(&duration, argumentValues[0]))
        return JS_EXCEPTION;
    palSleepMilliseconds(duration);
    return JS_UNDEFINED;
}

static int64_t getClockMilliseconds(void)
{
    JSPalTime t;
    jspal_get_time_monotonic(pal, &t);
    return t.tv_sec * 1000 + (t.tv_usec / 1000);
}

static JSValue js_agent_monotonicNow(JSContext *context, JSValue thisValue,
                                     int argumentCount, JSValue *argumentValues)
{
    return context->NewInt64(getClockMilliseconds());
}

static JSValue js_agent_getReport(JSContext *context, JSValue thisValue,
                                  int argumentCount, JSValue *argumentValues)
{
    ThreadLocalStorage *tls = (ThreadLocalStorage*)context->GetRuntime()->GetRuntimeOpaque();
    AgentReport *rep;
    JSValue returnValue;

    pthread_mutex_lock(&tls->reportMutex);
    if (listEmpty(&tls->reportList)) {
        rep = NULL;
    } else {
        rep = listEntry(tls->reportList.next, AgentReport, link);
        listDel(&rep->link);
    }
    pthread_mutex_unlock(&tls->reportMutex);
    if (rep) {
        returnValue = context->NewString(CString::FromNul(rep->str, CSTRING_MAX_LEN));
        free(rep->str);
        free(rep);
    } else {
        returnValue = JS_NULL;
    }
    return returnValue;
}

static JSValue jsAgentReport(JSContext *context, JSValue thisValue,
                               int argumentCount, JSValue *argumentValues)
{
    ThreadLocalStorage *tls = (ThreadLocalStorage*)context->GetRuntime()->GetRuntimeOpaque();
    const char *str;
    AgentReport *rep;

    str = context->ToCString(argumentValues[0]);
    if (!str)
        return JS_EXCEPTION;
    rep = (AgentReport*)malloc(sizeof(*rep));
    rep->str = strdup(str);
    context->FreeCString(str);

    pthread_mutex_lock(&tls->reportMutex);
    listAddTail(&rep->link, &tls->reportList);
    pthread_mutex_unlock(&tls->reportMutex);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry jsAgentFunctions[] = {
    /* only in main */
    JS_CFUNC_DEF("start", 1, jsAgentStart ),
    JS_CFUNC_DEF("getReport", 0, js_agent_getReport ),
    JS_CFUNC_DEF("broadcast", 2, jsAgentBroadcast ),
    /* only in agent */
    JS_CFUNC_DEF("report", 1, jsAgentReport ),
    JS_CFUNC_DEF("leaving", 0, jsAgentLeaving ),
    JS_CFUNC_DEF("receiveBroadcast", 1, js_agent_receiveBroadcast ),
    /* in both */
    JS_CFUNC_DEF("sleep", 1, jsAgentSleep ),
    JS_CFUNC_DEF("monotonicNow", 0, js_agent_monotonicNow ),
};

static JSValue jsNewAgent(JSContext *context)
{
    JSValue agent;
    agent = context->NewObject();
    context->SetPropertyFunctionList(agent, jsAgentFunctions,
                               countof(jsAgentFunctions));
    return agent;
}

static JSValue js_createRealm(JSContext *context, JSValue thisValue,
                              int argumentCount, JSValue *argumentValues)
{
    JSContext *ctx1;
    JSValue returnValue;

    ctx1 = context->GetRuntime()->NewContext();
    if (!ctx1)
        return context->ThrowOutOfMemory();
    returnValue = addHelpers1(ctx1);
    /* ctx1 has a refcount so it stays alive */
    JS_FreeContext(ctx1);
    return returnValue;
}

static JSValue js_IsHTMLDDA(JSContext *context, JSValue thisValue,
                            int argumentCount, JSValue *argumentValues)
{
    return JS_NULL;
}

static JSValue jsGc(JSContext *context, JSValueConst thisValue,
                     int argumentCount, JSValueConst *argumentValues)
{
    context->GetRuntime()->RunGC();
    return JS_UNDEFINED;
}

static JSValue addHelpers1(JSContext *context)
{
    JSValue globalObject;
    JSValue obj262, object;

    globalObject = JS_GetGlobalObject(context);

    context->SetPropertyStr(globalObject, CSTR("print"),
                      context->NewCFunction(jsPrint, CSTR("print"), 1));

    /* $262 special object used by the tests */
    obj262 = context->NewObject();
    context->SetPropertyStr(obj262, CSTR("detachArrayBuffer"),
                      context->NewCFunction(js_detachArrayBuffer,
                                      CSTR("detachArrayBuffer"), 1));
    context->SetPropertyStr(obj262, CSTR("evalScript"),
                      context->NewCFunction(js_evalScript,
                                      CSTR("evalScript"), 1));
    context->SetPropertyStr(obj262, CSTR("codePointRange"),
                      context->NewCFunction(js_string_codePointRange,
                                      CSTR("codePointRange"), 2));
    context->SetPropertyStr(obj262, CSTR("agent"), jsNewAgent(context));

    context->SetPropertyStr(obj262, CSTR("global"),
                      context->DupValue(globalObject));
    context->SetPropertyStr(obj262, CSTR("createRealm"),
                      context->NewCFunction(js_createRealm,
                                      CSTR("createRealm"), 0));
    object = context->NewCFunction(js_IsHTMLDDA, CSTR("IsHTMLDDA"), 0);
    context->SetIsHTMLDDA(object);
    context->SetPropertyStr(obj262, CSTR("IsHTMLDDA"), object);
    context->SetPropertyStr(obj262, CSTR("gc"),
                      context->NewCFunction(jsGc, CSTR("gc"), 0));

    context->SetPropertyStr(globalObject, CSTR("$262"), context->DupValue(obj262));

#ifdef CONFIG_TEMPORAL_INTL
    context->AddIntrinsicTemporal();
    context->AddIntrinsicIntl();
#endif

    context->FreeValue(globalObject);
    return obj262;
}

static void addHelpers(JSContext *context)
{
    context->FreeValue(addHelpers1(context));
}

static char *loadFile(const char *filename, size_t *lenp)
{
    char *buffer;
    size_t bufferLength;
    if (testZip.data)
        buffer = (char *)zipFind(&testZip, filename, &bufferLength);
    else
        buffer = (char *)jsLoadFile(NULL, &bufferLength, filename);
    if (!buffer)
        perrorExit(1, filename);
    if (lenp)
        *lenp = bufferLength;
    return buffer;
}

static int jsonModuleInitializeTest(JSContext *context, JSModuleDef *m)
{
    JSValue value;
    value = context->GetModulePrivateValue(m);
    context->SetModuleExport(m, CSTR("default"), value);
    return 0;
}

static JSModuleDef *jsModuleLoaderTest(JSContext *context,
                                          const char *module_name, void *opaque,
                                          JSValueConst attributes)
{
    size_t bufferLength;
    uint8_t *buffer;
    JSModuleDef *m;
    char *filename, *slash, path[1024];
    int type;
    JSValue value;
    
    // interpret import("bar.js") from path/to/foo.js as
    // import("path/to/bar.js") but leave import("./bar.js") untouched
    filename = (char*)opaque;
    if (!strchr(module_name, '/')) {
        slash = strrchr(filename, '/');
        if (slash) {
            snprintf(path, sizeof(path), "%.*s/%s",
                     (int)(slash - filename), filename, module_name);
            module_name = path;
        }
    }

    type = jsModuleImportType(context, attributes);
    if (type < 0)
        return NULL;

    if (testZip.data)
        buffer = (uint8_t *)zipFind(&testZip, module_name, &bufferLength);
    else
        buffer = jsLoadFile(context, &bufferLength, module_name);
    if (!buffer) {
        context->ThrowReferenceError("could not load module filename '%s'",
                               module_name);
        return NULL;
    }

    switch(type) {
    case JS_IMPORT_TYPE_JS:
        value = context->Eval((char *)buffer, bufferLength, module_name,
                      JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        break;
    case JS_IMPORT_TYPE_JSON:
        value = context->ParseJSON((char *)buffer, bufferLength, module_name);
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

    if (!zipOwns(&testZip, buffer))
        jsFree(context, buffer);
    if (JS_IsException(value))
        return NULL;

    if (type == JS_IMPORT_TYPE_JS) {
        /* the module is already referenced, so we must free it */
        m = (JSModuleDef *)value.asPointer();
        context->FreeValue(value);
    } else {
        m = context->NewCModule(CString::FromNul(module_name, CSTRING_MAX_LEN), jsonModuleInitializeTest);
        if (!m) {
            context->FreeValue(value);
            return NULL;
        }
        /* only export the "default" symbol which will contain the JSON object */
        context->AddModuleExport(m, CSTR("default"));
        context->SetModulePrivateValue(m, value);
    }
    return m;
}

int isLineSep(char c)
{
    return (c == '\0' || c == '\n' || c == '\r');
}

char *findLine(const char *str, const char *line)
{
    if (str) {
        const char *p;
        int length = strlen(line);
        for (p = str; (p = strstr(p, line)) != NULL; p += length + 1) {
            if ((p == str || isLineSep(p[-1])) && isLineSep(p[length]))
                return (char *)p;
        }
    }
    return NULL;
}

int isWordSep(char c)
{
    return (c == '\0' || isspace((unsigned char)c) || c == ',');
}

char *findWord(const char *str, const char *word)
{
    const char *p;
    int length = strlen(word);
    if (str && length) {
        for (p = str; (p = strstr(p, word)) != NULL; p += length) {
            if ((p == str || isWordSep(p[-1])) && isWordSep(p[length]))
                return (char *)p;
        }
    }
    return NULL;
}

/* handle exclude directories */
void updateExcludeDirs(void)
{
    namelistT *lp = &testList;
    namelistT *ep = &excludeList;
    namelistT *dp = &excludeDirectoryList;
    char *name;
    int i, j, count;

    /* split directories from exclude_list */
    for (count = i = 0; i < ep->count; i++) {
        name = ep->array[i];
        if (hasSuffix(name, "/")) {
            namelistAdd(dp, NULL, name);
            free(name);
        } else {
            ep->array[count++] = name;
        }
    }
    ep->count = count;

    namelistSort(dp, TRUE);

    /* filter out excluded directories */
    for (count = i = 0; i < lp->count; i++) {
        name = lp->array[i];
        for (j = 0; j < dp->count; j++) {
            if (hasPrefix(name, dp->array[j])) {
                testExcluded++;
                free(name);
                name = NULL;
                break;
            }
        }
        if (name) {
            lp->array[count++] = name;
        }
    }
    lp->count = count;
}

void loadConfig(const char *filename, const char *ignore)
{
    char buffer[1024];
    FILE *f;
    char *base_name;
    enum {
        SECTION_NONE = 0,
        SECTION_CONFIG,
        SECTION_EXCLUDE,
        SECTION_FEATURES,
        SECTION_TESTS,
    } section = SECTION_NONE;
    int lineno = 0;

    f = fopen(filename, "rb");
    if (!f) {
        perrorExit(1, filename);
    }
    base_name = getBasename(filename);

    while (fgets(buffer, sizeof(buffer), f) != NULL) {
        char *p, *q;
        lineno++;
        p = stringStrip(buffer);
        if (*p == '#' || *p == ';' || *p == '\0')
            continue;  /* line comment */

        if (*p == "[]"[0]) {
            /* new section */
            p++;
            p[strcspn(p, "]")] = '\0';
            if (stringEqual(p, "config"))
                section = SECTION_CONFIG;
            else if (stringEqual(p, "exclude"))
                section = SECTION_EXCLUDE;
            else if (stringEqual(p, "features"))
                section = SECTION_FEATURES;
            else if (stringEqual(p, "tests"))
                section = SECTION_TESTS;
            else
                section = SECTION_NONE;
            continue;
        }
        q = strchr(p, '=');
        if (q) {
            /* setting: name=value */
            *q++ = '\0';
            q = stringStrip(q);
        }
        switch (section) {
        case SECTION_CONFIG:
            if (!q) {
                printf("%s:%d: syntax error\n", filename, lineno);
                continue;
            }
            if (strstr(ignore, p)) {
                printf("%s:%d: ignoring %s=%s\n", filename, lineno, p, q);
                continue;
            }
            if (stringEqual(p, "style")) {
                new_style = stringEqual(q, "new");
                continue;
            }
            if (stringEqual(p, "testdir")) {
                testDirectory = composePath(base_name, q);
                continue;
            }
            if (stringEqual(p, "harnessdir")) {
                harnessDirectory = composePath(base_name, q);
                continue;
            }
            if (stringEqual(p, "harnessexclude")) {
                str_append(&harnessExclude, " ", q);
                continue;
            }
            if (stringEqual(p, "features")) {
                str_append(&harnessFeatures, " ", q);
                continue;
            }
            if (stringEqual(p, "skip-features")) {
                str_append(&harnessSkipFeatures, " ", q);
                continue;
            }
            if (stringEqual(p, "mode")) {
                if (stringEqual(q, "default") || stringEqual(q, "default-nostrict"))
                    testMode = TEST_DEFAULT_NOSTRICT;
                else if (stringEqual(q, "default-strict"))
                    testMode = TEST_DEFAULT_STRICT;
                else if (stringEqual(q, "nostrict"))
                    testMode = TEST_NOSTRICT;
                else if (stringEqual(q, "strict"))
                    testMode = TEST_STRICT;
                else if (stringEqual(q, "all") || stringEqual(q, "both"))
                    testMode = TEST_ALL;
                else
                    fatal(2, "unknown test mode: %s", q);
                continue;
            }
            if (stringEqual(p, "strict")) {
                if (stringEqual(q, "skip") || stringEqual(q, "no"))
                    testMode = TEST_NOSTRICT;
                continue;
            }
            if (stringEqual(p, "nostrict")) {
                if (stringEqual(q, "skip") || stringEqual(q, "no"))
                    testMode = TEST_STRICT;
                continue;
            }
            if (stringEqual(p, "async")) {
                skipAsync = !stringEqual(q, "yes");
                continue;
            }
            if (stringEqual(p, "module")) {
                skipModule = !stringEqual(q, "yes");
                continue;
            }
            if (stringEqual(p, "verbose")) {
                verbose = stringEqual(q, "yes");
                continue;
            }
            if (stringEqual(p, "errorfile")) {
                errorFilename = composePath(base_name, q);
                continue;
            }
            if (stringEqual(p, "excludefile")) {
                char *path = composePath(base_name, q);
                namelistLoad(&excludeList, path);
                free(path);
                continue;
            }
            if (stringEqual(p, "reportfile")) {
                reportFilename = composePath(base_name, q);
                continue;
            }
        case SECTION_EXCLUDE:
            namelistAdd(&excludeList, base_name, p);
            break;
        case SECTION_FEATURES:
            if (!q || stringEqual(q, "yes"))
                str_append(&harnessFeatures, " ", p);
            else
                str_append(&harnessSkipFeatures, " ", p);
            break;
        case SECTION_TESTS:
            namelistAdd(&testList, base_name, p);
            break;
        default:
            /* ignore settings in other sections */
            break;
        }
    }
    fclose(f);
    free(base_name);
}

char *findError(const char *filename, int *pline, int isStrict)
{
    if (errorFile) {
        size_t length = strlen(filename);
        const char *p, *q, *r;
        int line;

        for (p = errorFile; (p = strstr(p, filename)) != NULL; p += length) {
            if ((p == errorFile || p[-1] == '\n' || p[-1] == '(') && p[length] == ':') {
                q = p + length;
                line = 1;
                if (*q == ':') {
                    line = strtol(q + 1, (char**)&q, 10);
                    if (*q == ':')
                        q++;
                }
                while (*q == ' ') {
                    q++;
                }
                /* check strict mode indicator */
                if (!strstart(q, "strict mode: ", &q) != !isStrict)
                    continue;
                r = q = skipPrefix(q, "unexpected error: ");
                r += strcspn(r, "\n");
                while (r[0] == '\n' && r[1] && strncmp(r + 1, filename, 8)) {
                    r++;
                    r += strcspn(r, "\n");
                }
                /* tolerate CRLF line endings in the error file */
                if (r > q && r[-1] == '\r')
                    r--;
                if (pline)
                    *pline = line;
                return strdupLength(q, r - q);
            }
        }
    }
    return NULL;
}

int skipComments(const char *str, int line, int *pline)
{
    const char *p;
    int c;

    p = str;
    while ((c = (unsigned char)*p++) != '\0') {
        if (isspace(c)) {
            if (c == '\n')
                line++;
            continue;
        }
        if (c == '/' && *p == '/') {
            while (*++p && *p != '\n')
                continue;
            continue;
        }
        if (c == '/' && *p == '*') {
            for (p += 1; *p; p++) {
                if (*p == '\n') {
                    line++;
                    continue;
                }
                if (*p == '*' && p[1] == '/') {
                    p += 2;
                    break;
                }
            }
            continue;
        }
        break;
    }
    if (pline)
        *pline = line;

    return p - str;
}

int longestMatch(const char *str, const char *find, int position, int *ppos, int line, int *pline)
{
    int length, maxlen;

    maxlen = 0;

    if (*find) {
        const char *p;
        for (p = str + position; *p; p++) {
            if (*p == *find) {
                for (length = 1; p[length] && p[length] == find[length]; length++)
                    continue;
                if (length > maxlen) {
                    maxlen = length;
                    if (ppos)
                        *ppos = p - str;
                    if (pline)
                        *pline = line;
                    if (!find[length])
                        break;
                }
            }
            if (*p == '\n')
                line++;
        }
    }
    return maxlen;
}

static __attribute__((__format__(__printf__, 1, 2))) void printError(const char *format, ...)
{
    va_list ap;
    if (updateErrors) {
        char buffer[256], *str;
        int length;

        va_start(ap, format);
        length = vsnprintf(buffer, sizeof(buffer), format, ap);
        va_end(ap);
        if (length >= sizeof(buffer)) {
            str = (char*)malloc(length + 1);
            va_start(ap, format);
            vsnprintf(str, length + 1, format, ap);
            va_end(ap);
        } else {
            str = buffer;
        }
        pthread_mutex_lock(&errorListMutex);
        namelistAdd(&errorList, NULL, str);
        pthread_mutex_unlock(&errorListMutex);
        if (str != buffer)
            free(str);
    } else {
        va_start(ap, format);
        vprintf(format, ap);
        va_end(ap);
    }
}

static int evalBuffer(JSContext *context, const char *buffer, size_t bufferLength,
                    const char *filename, int isTest, int is_negative,
                    const char *error_type, FILE *outfile, int evalFlags,
                    int isAsync)
{
    ThreadLocalStorage *tls = (ThreadLocalStorage*)context->GetRuntime()->GetRuntimeOpaque();
    JSValue resultValue, exceptionValue;
    int returnValue, errorLine, position, positionLine;
    BOOL isError, hasErrorLine, returnValuePromise;
    const char *errorName;
    int64_t delay;
    
    position = skipComments(buffer, 1, &positionLine);
    errorLine = positionLine;
    hasErrorLine = FALSE;
    exceptionValue = JS_UNDEFINED;
    errorName = NULL;

    /* a module evaluation returns a promise */
    returnValuePromise = ((evalFlags & JS_EVAL_TYPE_MODULE) != 0);
    tls->asyncDone = 0; /* counter of "Test262:AsyncTestComplete" messages */

    resultValue = context->Eval(buffer, bufferLength, filename, evalFlags);

    if ((isAsync || returnValuePromise) && !JS_IsException(resultValue)) {
        JSValue promise = JS_UNDEFINED;
        if (returnValuePromise) {
            promise = resultValue;
        } else {
            context->FreeValue(resultValue);
        }
        for(;;) {
            returnValue = context->GetRuntime()->ExecutePendingJob(NULL);
            if (returnValue < 0) {
                resultValue = JS_EXCEPTION;
                break;
            } 
            delay = context->AtomicsPollWaiters();
            if (returnValue == 0) {
                if (delay >= 0) {
                    /* don't exit if there are asynchronous waiters left */
                    continue;
                }
                if (isAsync) {
                    /* test if the test called $DONE() once */
                    if (tls->asyncDone != 1) {
                        resultValue = context->ThrowTypeError("$DONE() not called");
                    } else {
                        resultValue = JS_UNDEFINED;
                    }
                } else {
                    /* check that the returned promise is fulfilled */
                    JSPromiseStateEnum state = context->PromiseState(promise);
                    if (state == JS_PROMISE_FULFILLED)
                        resultValue = JS_UNDEFINED;
                    else if (state == JS_PROMISE_REJECTED)
                        resultValue = context->Throw(context->PromiseResult(promise));
                    else
                        resultValue = context->ThrowTypeError("promise is pending");
                }
                break;
            }
        }
        context->FreeValue(promise);
    }

    if (JS_IsException(resultValue)) {
        exceptionValue = context->GetException();
        isError = context->IsError(exceptionValue);
        /* XXX: should get the filename and line number */
        if (outfile) {
            if (!isError) {
                fprintf(outfile, "%sThrow: ", (evalFlags & JS_EVAL_FLAG_STRICT) ?
                        "strict mode: " : "");
                jsDumpObject(context, outfile, exceptionValue);
            } else {
                jsPrint(context, JS_NULL, 1, &exceptionValue);
            }
        }
        if (isError) {
            JSValue name, stack;
            const char *stackString;

            name = context->GetPropertyStr(exceptionValue, CSTR("name"));
            errorName = context->ToCString(name);
            stack = context->GetPropertyStr(exceptionValue, CSTR("stack"));
            if (!JS_IsUndefined(stack)) {
                stackString = context->ToCString(stack);
                if (stackString) {
                    const char *p;
                    int length;

                    if (outfile)
                        fprintf(outfile, "%s", stackString);

                    length = strlen(filename);
                    p = strstr(stackString, filename);
                    if (p != NULL && p[length] == ':') {
                        errorLine = atoi(p + length + 1);
                        hasErrorLine = TRUE;
                    }
                    context->FreeCString(stackString);
                }
            }
            context->FreeValue(stack);
            context->FreeValue(name);
        }
        if (is_negative) {
            returnValue = 0;
            if (error_type) {
                char *errorClass;
                const char *msg;

                msg = context->ToCString(exceptionValue);
                errorClass = strdupLength(msg, strcspn(msg, ":"));
                if (!stringEqual(errorClass, error_type))
                    returnValue = -1;
                free(errorClass);
                context->FreeCString(msg);
            }
        } else {
            returnValue = -1;
        }
    } else {
        if (is_negative)
            returnValue = -1;
        else
            returnValue = 0;
    }

    if (verbose && isTest) {
        JSValue msgValue = JS_UNDEFINED;
        const char *msg = NULL;
        int sLine;
        char *s = findError(filename, &sLine, evalFlags & JS_EVAL_FLAG_STRICT);
        const char *strictMode = (evalFlags & JS_EVAL_FLAG_STRICT) ? "strict mode: " : "";

        if (!JS_IsUndefined(exceptionValue)) {
            msgValue = context->ToString(exceptionValue);
            msg = context->ToCString(msgValue);
        }
        if (is_negative) {  // expect error
            if (returnValue == 0) {
                if (msg && s &&
                    (stringEqual(s, "expected error") ||
                     strstart(s, "unexpected error type:", NULL) ||
                     stringEqual(s, msg))) {     // did not have error yet
                    if (!hasErrorLine) {
                        longestMatch(buffer, msg, position, &position, positionLine, &errorLine);
                    }
                    printf("%s:%d: %sOK, now has error %s\n",
                           filename, errorLine, strictMode, msg);
                    atomic_inc(&fixedErrors);
                }
            } else {
                if (!s) {   // not yet reported
                    if (msg) {
                        printError("%s:%d: %sunexpected error type: %s\n",
                                    filename, errorLine, strictMode, msg);
                    } else {
                        printError("%s:%d: %sexpected error\n",
                                    filename, errorLine, strictMode);
                    }
                    atomic_inc(&newErrors);
                }
            }
        } else {            // should not have error
            if (msg) {
                if (!s || !stringEqual(s, msg)) {
                    if (!hasErrorLine) {
                        char *p = skipPrefix(msg, "Test262 Error: ");
                        if (strstr(p, "Test case returned non-true value!")) {
                            longestMatch(buffer, "runTestCase", position, &position, positionLine, &errorLine);
                        } else {
                            longestMatch(buffer, p, position, &position, positionLine, &errorLine);
                        }
                    }
                    printError("%s:%d: %s%s%s\n", filename, errorLine, strictMode,
                                errorFile ? "unexpected error: " : "", msg);

                    if (s && (!stringEqual(s, msg) || errorLine != sLine)) {
                        printf("%s:%d: %sprevious error: %s\n", filename, sLine, strictMode, s);
                        atomic_inc(&changedErrors);
                    } else {
                        atomic_inc(&newErrors);
                    }
                }
            } else {
                if (s) {
                    printf("%s:%d: %sOK, fixed error: %s\n", filename, sLine, strictMode, s);
                    atomic_inc(&fixedErrors);
                }
            }
        }
        context->FreeValue(msgValue);
        context->FreeCString(msg);
        free(s);
    }
    context->FreeCString(errorName);
    context->FreeValue(exceptionValue);
    context->FreeValue(resultValue);
    return returnValue;
}

static int evalFile(JSContext *context, const char *base, const char *p,
                     int evalFlags)
{
    char *buffer;
    size_t bufferLength;
    char *filename = composePath(base, p);

    if (harnessZip.data)
        buffer = (char *)zipFind(&harnessZip, filename, &bufferLength);
    else
        buffer = (char *)jsLoadFile(NULL, &bufferLength, filename);
    if (!buffer) {
        warning("cannot load %s", filename);
        goto fail;
    }
    if (evalBuffer(context, buffer, bufferLength, filename, FALSE, FALSE, NULL, stderr,
                 evalFlags, FALSE)) {
        warning("error evaluating %s", filename);
        goto fail;
    }
    if (!zipOwns(&harnessZip, buffer))
        free(buffer);
    free(filename);
    return 0;

fail:
    if (!zipOwns(&harnessZip, buffer))
        free(buffer);
    free(filename);
    return 1;
}

char *extractDescriptor(const char *buffer, char style)
{
    const char *p, *descriptorStart;
    char *descriptor;
    int length;

    p = buffer;
    while (*p != '\0') {
        if (p[0] == '/' && p[1] == '*' && p[2] == style && p[3] != '/') {
            p += 3;
            descriptorStart = p;
            while (*p != '\0' && (p[0] != '*' || p[1] != '/'))
                p++;
            if (*p == '\0') {
                warning("Expecting end of desc comment");
                return NULL;
            }
            length = p - descriptorStart;
            descriptor = (char*)malloc(length + 1);
            memcpy(descriptor, descriptorStart, length);
            descriptor[length] = '\0';
            return descriptor;
        } else {
            p++;
        }
    }
    return NULL;
}

static char *find_tag(char *descriptor, const char *tag, int *state)
{
    char *p;
    p = strstr(descriptor, tag);
    if (p) {
        p += strlen(tag);
        *state = 0;
    }
    return p;
}

static char *get_option(char **pp, int *state)
{
    char *p, *p0, *option = NULL;
    if (*pp) {
        for (p = *pp;; p++) {
            switch (*p) {
            case '[':
                *state += 1;
                continue;
            case ']':
                *state -= 1;
                if (*state > 0)
                    continue;
                p = NULL;
                break;
            case ' ':
            case '\t':
            case '\r':
            case ',':
            case '-':
                continue;
            case '\n':
                if (*state > 0 || p[1] == ' ')
                    continue;
                p = NULL;
                break;
            case '\0':
                p = NULL;
                break;
            default:
                p0 = p;
                p += strcspn(p0, " \t\r\n,]");
                option = strdupLength(p0, p - p0);
                break;
            }
            break;
        }
        *pp = p;
    }
    return option;
}

void updateStats(JSRuntime *runtime, const char *filename) {
    JSMemoryUsage stats;
    runtime->ComputeMemoryUsage(&stats);

    pthread_mutex_lock(&statsMutex);
    if (statsCount++ == 0) {
        statsAvg = statsAll = statsMinimum = statsMaximum = stats;
        statsMinimumFilename = strdup(filename);
        statsMaximumFilename = strdup(filename);
    } else {
        if (statsMaximum.mallocSize < stats.mallocSize) {
            statsMaximum = stats;
            free(statsMaximumFilename);
            statsMaximumFilename = strdup(filename);
        }
        if (statsMinimum.mallocSize > stats.mallocSize) {
            statsMinimum = stats;
            free(statsMinimumFilename);
            statsMinimumFilename = strdup(filename);
        }

#define update(f)  statsAvg.f = (statsAll.f += stats.f) / statsCount
        update(mallocCount);
        update(mallocSize);
        update(memoryUsedCount);
        update(memoryUsedSize);
        update(atomCount);
        update(atomSize);
        update(stringCount);
        update(str_size);
        update(objectCount);
        update(obj_size);
        update(prop_count);
        update(propertySize);
        update(shapeCount);
        update(shapeSize);
        update(jsFunctionCount);
        update(jsFunctionSize);
        update(jsFunctionCodeSize);
        update(jsFunctionPc2lineCount);
        update(jsFunctionPc2lineSize);
        update(cFunctionCount);
        update(array_count);
        update(fastArrayCount);
        update(fastArrayElements);
    }
#undef update
    pthread_mutex_unlock(&statsMutex);
}

int runTestBuffer(ThreadLocalStorage *tls,
                 const char *filename, const char *harness, namelistT *ip,
                 char *buffer, size_t bufferLength, const char* error_type,
                 int evalFlags, BOOL is_negative, BOOL isAsync,
                 BOOL canBlock)
{
    JSRuntime *runtime;
    JSContext *context;
    int i, returnValue;

    runtime = JS_NewRuntime();
    if (runtime && getenv("QJS_VMOPT")) runtime->vmOpt = atoi(getenv("QJS_VMOPT"));
    if (runtime && getenv("QJS_IRDUMP")) runtime->dumpIr = 1;
    if (runtime == NULL) {
        fatal(1, "JS_NewRuntime failure");
    }
    runtime->SetMemoryLimit(TEST262_MEMORY_LIMIT);
    runtime->SetRuntimeStack(NULL, TEST262_STACK_SIZE);
    runtime->SetRuntimeOpaque(tls);
    context = runtime->NewContext();
    if (context == NULL) {
        runtime->FreeRuntime();
        fatal(1, "JS_NewContext failure");
    }
    runtime->SetRuntimeInfo(filename);

    runtime->SetCanBlock(canBlock);

    /* loader for ES6 modules */
    runtime->SetModuleLoaderFunc2(NULL, jsModuleLoaderTest, NULL, (void *)filename);

    addHelpers(context);

    for (i = 0; i < ip->count; i++) {
        if (evalFile(context, harness, ip->array[i],
                      JS_EVAL_TYPE_GLOBAL)) {
            fatal(1, "error including %s for %s", ip->array[i], filename);
        }
    }

    returnValue = evalBuffer(context, buffer, bufferLength, filename, TRUE, is_negative,
                   error_type, outfile, evalFlags, isAsync);
    returnValue = (returnValue != 0);

    if (dumpMemory) {
        updateStats(runtime, filename);
    }
    jsAgentFree(context);
    JS_FreeContext(context);
    runtime->FreeRuntime();
    return returnValue;
}

int runTest(ThreadLocalStorage *tls, const char *filename, int index)
{
    char harnessbuf[1024];
    char *harness;
    char *buffer;
    size_t bufferLength;
    char *descriptor, *p;
    char *error_type;
    int returnValue, evalFlags, useStrict, useNostrict;
    BOOL is_negative, isNostrict, isOnlystrict, isAsync, isModule, skip;
    BOOL canBlock;
    namelistT includeList = { 0 }, *ip = &includeList;

    isNostrict = isOnlystrict = is_negative = isAsync = isModule = skip = FALSE;
    canBlock = TRUE;
    error_type = NULL;
    buffer = loadFile(filename, &bufferLength);

    harness = harnessDirectory;

    if (new_style) {
        if (!harness) {
            p = (char *)strstr(filename, "test/");
            if (p) {
                snprintf(harnessbuf, sizeof(harnessbuf), "%.*s%s",
                         (int)(p - filename), filename, "harness");
            } else {
                pstrcpy(harnessbuf, sizeof(harnessbuf), "");
            }
            harness = harnessbuf;
        }
        namelistAdd(ip, NULL, "sta.js");
        namelistAdd(ip, NULL, "assert.js");
        /* extract the YAML frontmatter */
        descriptor = extractDescriptor(buffer, '-');
        if (descriptor) {
            char *ifile, *option;
            int state;
            p = find_tag(descriptor, "includes:", &state);
            if (p) {
                while ((ifile = get_option(&p, &state)) != NULL) {
                    // skip unsupported harness files
                    if (findWord(harnessExclude, ifile)) {
                        skip |= 1;
                    } else {
                        namelistAdd(ip, NULL, ifile);
                    }
                    free(ifile);
                }
            }
            p = find_tag(descriptor, "flags:", &state);
            if (p) {
                while ((option = get_option(&p, &state)) != NULL) {
                    if (stringEqual(option, "noStrict") ||
                        stringEqual(option, "raw")) {
                        isNostrict = TRUE;
                        skip |= (testMode == TEST_STRICT);
                    }
                    else if (stringEqual(option, "onlyStrict")) {
                        isOnlystrict = TRUE;
                        skip |= (testMode == TEST_NOSTRICT);
                    }
                    else if (stringEqual(option, "async")) {
                        isAsync = TRUE;
                        skip |= skipAsync;
                    }
                    else if (stringEqual(option, "module")) {
                        isModule = TRUE;
                        skip |= skipModule;
                    }
                    else if (stringEqual(option, "CanBlockIsFalse")) {
                        canBlock = FALSE;
                    }
                    free(option);
                }
            }
            p = find_tag(descriptor, "negative:", &state);
            if (p) {
                /* XXX: should extract the phase */
                char *q = find_tag(p, "type:", &state);
                if (q) {
                    while (isspace((unsigned char)*q))
                        q++;
                    error_type = strdupLength(q, strcspn(q, " \n"));
                }
                is_negative = TRUE;
            }
            p = find_tag(descriptor, "features:", &state);
            if (p) {
                while ((option = get_option(&p, &state)) != NULL) {
                    char *p1;
                    if (findWord(harnessFeatures, option)) {
                        /* feature is enabled */
                    } else if ((p1 = findWord(harnessSkipFeatures, option)) != NULL) {
                        /* skip disabled feature */
                        if (harnessSkipFeaturesCount)
                            harnessSkipFeaturesCount[p1 - harnessSkipFeatures]++;
                        skip |= 1;
                    } else {
                        /* feature is not listed: skip and warn */
                        printf("%s:%d: unknown feature: %s\n", filename, 1, option);
                        skip |= 1;
                    }
                    free(option);
                }
            }
            free(descriptor);
        }
        if (isAsync)
            namelistAdd(ip, NULL, "doneprintHandle.js");
    } else {
        char *ifile;

        if (!harness) {
            p = (char *)strstr(filename, "test/");
            if (p) {
                snprintf(harnessbuf, sizeof(harnessbuf), "%.*s%s",
                         (int)(p - filename), filename, "test/harness");
            } else {
                pstrcpy(harnessbuf, sizeof(harnessbuf), "");
            }
            harness = harnessbuf;
        }

        namelistAdd(ip, NULL, "sta.js");

        /* include extra harness files */
        for (p = buffer; (p = strstr(p, "$INCLUDE(\"")) != NULL; p++) {
            p += 10;
            ifile = strdupLength(p, strcspn(p, "\""));
            // skip unsupported harness files
            if (findWord(harnessExclude, ifile)) {
                skip |= 1;
            } else {
                namelistAdd(ip, NULL, ifile);
            }
            free(ifile);
        }

        /* locate the old style configuration comment */
        descriptor = extractDescriptor(buffer, '*');
        if (descriptor) {
            if (strstr(descriptor, "@noStrict")) {
                isNostrict = TRUE;
                skip |= (testMode == TEST_STRICT);
            }
            if (strstr(descriptor, "@onlyStrict")) {
                isOnlystrict = TRUE;
                skip |= (testMode == TEST_NOSTRICT);
            }
            if (strstr(descriptor, "@negative")) {
                /* XXX: should extract the regex to check error type */
                is_negative = TRUE;
            }
            free(descriptor);
        }
    }

    if (outfile && index >= 0) {
        fprintf(outfile, "%d: %s%s%s%s%s%s%s\n", index, filename,
                isNostrict ? "  @noStrict" : "",
                isOnlystrict ? "  @onlyStrict" : "",
                isAsync ? "  async" : "",
                isModule ? "  module" : "",
                is_negative ? "  @negative" : "",
                skip ? "  SKIPPED" : "");
        fflush(outfile);
    }

    useStrict = useNostrict = 0;
    /* XXX: should remove 'test_mode' or simplify it just to force
       strict or non strict mode for single file tests */
    switch (testMode) {
    case TEST_DEFAULT_NOSTRICT:
        if (isOnlystrict)
            useStrict = 1;
        else
            useNostrict = 1;
        break;
    case TEST_DEFAULT_STRICT:
        if (isNostrict)
            useNostrict = 1;
        else
            useStrict = 1;
        break;
    case TEST_NOSTRICT:
        if (!isOnlystrict)
            useNostrict = 1;
        break;
    case TEST_STRICT:
        if (!isNostrict)
            useStrict = 1;
        break;
    case TEST_ALL:
        if (isModule) {
            useNostrict = 1;
        } else {
            if (!isNostrict)
                useStrict = 1;
            if (!isOnlystrict)
                useNostrict = 1;
        }
        break;
    }

    if (skip || useStrict + useNostrict == 0) {
        atomic_inc(&testSkipped);
        returnValue = -2;
    } else {
        clock_t clocks;

        if (isModule) {
            evalFlags = JS_EVAL_TYPE_MODULE;
        } else {
            evalFlags = JS_EVAL_TYPE_GLOBAL;
        }
        clocks = clock();
        returnValue = 0;
        if (useNostrict) {
            returnValue = runTestBuffer(tls, filename, harness, ip, buffer, bufferLength,
                               error_type, evalFlags, is_negative, isAsync,
                               canBlock);
        }
        /* we avoid running the strict mode test if there was an error
           in the nostrict case to have a single error report per
           test */
        if (useStrict && returnValue == 0) {
            returnValue |= runTestBuffer(tls, filename, harness, ip, buffer, bufferLength,
                                error_type, evalFlags | JS_EVAL_FLAG_STRICT,
                                is_negative, isAsync, canBlock);
        }
        clocks = clock() - clocks;

        atomic_inc(&testCount);
        if (returnValue) {
            atomic_inc(&testFailed);
            if (outfile) {
                /* do not output a failure number to minimize diff */
                fprintf(outfile, "  FAILED\n");
            }
        }
        
        if (outfile && index >= 0 && clocks >= CLOCKS_PER_SEC / 10) {
            /* output timings for tests that take more than 100 ms */
            fprintf(outfile, " time: %d ms\n", (int)(clocks * 1000LL / CLOCKS_PER_SEC));
        }
    }
    namelistFree(&includeList);
    free(error_type);
    if (!zipOwns(&testZip, buffer))
        free(buffer);

    return returnValue;
}

/* run a test when called by test262-harness+eshost */
int runTest262HarnessTest(ThreadLocalStorage *tls,
                             const char *filename, BOOL isModule, BOOL canBlock)
{
    JSRuntime *runtime;
    JSContext *context;
    char *buffer;
    size_t bufferLength;
    int evalFlags, returnValueCode, returnValue;
    JSValue resultValue;
    int64_t delay;
    
    outfile = stdout; /* for js_print */

    runtime = JS_NewRuntime();
    if (runtime && getenv("QJS_VMOPT")) runtime->vmOpt = atoi(getenv("QJS_VMOPT"));
    if (runtime && getenv("QJS_IRDUMP")) runtime->dumpIr = 1;
    if (runtime == NULL) {
        fatal(1, "JS_NewRuntime failure");
    }
    runtime->SetMemoryLimit(TEST262_MEMORY_LIMIT);
    runtime->SetRuntimeStack(NULL, TEST262_STACK_SIZE);
    runtime->SetRuntimeOpaque(tls);
    context = runtime->NewContext();
    if (context == NULL) {
        runtime->FreeRuntime();
        fatal(1, "JS_NewContext failure");
    }
    runtime->SetRuntimeInfo(filename);

    runtime->SetCanBlock(canBlock);

    /* loader for ES6 modules */
    runtime->SetModuleLoaderFunc2(NULL, jsModuleLoaderTest, NULL, (void *)filename);

    addHelpers(context);

    buffer = loadFile(filename, &bufferLength);

    if (isModule) {
      evalFlags = JS_EVAL_TYPE_MODULE;
    } else {
      evalFlags = JS_EVAL_TYPE_GLOBAL;
    }
    resultValue = context->Eval(buffer, bufferLength, filename, evalFlags);
    returnValueCode = 0;
    if (JS_IsException(resultValue)) {
       test262DumpError(context);
       returnValueCode = 1;
    } else {
        JSValue promise = JS_UNDEFINED;
        if (isModule) {
            promise = resultValue;
        } else {
            context->FreeValue(resultValue);
        }
        for(;;) {
            returnValue = context->GetRuntime()->ExecutePendingJob(NULL);
            if (returnValue < 0) {
                test262DumpError(context);
                returnValueCode = 1;
                break;
            }
            delay = context->AtomicsPollWaiters();
            if (returnValue == 0 && delay < 0) {
                break;
            }
        }
        /* dump the error if the module returned an error. */
        if (isModule) {
            JSPromiseStateEnum state = context->PromiseState(promise);
            if (state == JS_PROMISE_REJECTED) {
                context->Throw(context->PromiseResult(promise));
                test262DumpError(context);
                returnValueCode = 1;
            }
        }
        context->FreeValue(promise);
    }
    if (!zipOwns(&testZip, buffer))
        free(buffer);
    jsAgentFree(context);
    JS_FreeContext(context);
    runtime->FreeRuntime();
    return returnValueCode;
}

static int pthreadConditionTimedwait2(pthread_cond_t *condition, pthread_mutex_t *mutex, int timeout)
{
    JSPalTime ts;

    jspal_get_time(pal, &ts);
    ts.tv_sec += timeout / 1000;
    ts.tv_usec += (timeout % 1000) * 1000;
    if (ts.tv_usec >= 1000000) {
        ts.tv_usec -= 1000000;
        ts.tv_sec++;
    }
    return pthread_cond_timedwait(condition, mutex, &ts);
}

void *showProgress(void *opaque)
{
    int testSkipped1, testFailed1, testCount1;

    pthread_mutex_lock(&progressMutex);
    for(;;) {
        pthreadConditionTimedwait2(&progressCondition, &progressMutex, 50);

        testFailed1 = (int)jspal_atomic_load_32((uint32_t*)&testFailed);
        testCount1 = (int)jspal_atomic_load_32((uint32_t*)&testCount);
        testSkipped1 = (int)jspal_atomic_load_32((uint32_t*)&testSkipped);

        if (compact) {
            static int lastTestSkipped;
            static int lastTestFailed;
            static int dots;
            char c = '.';
            
            if (testSkipped1 > lastTestSkipped)
                c = '-';
            if (testFailed1 > lastTestFailed)
                c = '!';
            lastTestSkipped = testSkipped1;
            lastTestFailed = testFailed1;

            fputc(c, stderr);
            if (progressExitRequest || ++dots % 60 == 0) {
                fprintf(stderr, " %d/%d/%d\n",
                        testFailed1, testCount1, testSkipped1);
            }
        } else {
            /* output progress indicator: erase end of line and return to col 0 */
            fprintf(stderr, "%d/%d/%d\033[K\r",
                    testFailed1, testCount1, testSkipped1);
        }
        fflush(stderr);
        if (progressExitRequest)
            break;
    }
    pthread_mutex_unlock(&progressMutex);
    return NULL;
}

enum { INCLUDE, EXCLUDE, SKIP };

int includeExcludeOrSkip(int i) // naming is hard...
{
    if (namelistFind(&excludeList, testList.array[i]) >= 0)
        return EXCLUDE;
    if (i < start_index)
        return SKIP;
    if (stopIndex >= 0 && i > stopIndex)
        return SKIP;
    return INCLUDE;
}

typedef struct {
    pthread_t tid;
    int threadIndex;
} RunTestDirThread;

void *runTestDirectoryList(void *opaque)
{
    RunTestDirThread *th = (RunTestDirThread*)opaque;
    ThreadLocalStorage tlsS, *tls = &tlsS;
    namelistT *lp = &testList;
    int i;
    
    initializeThreadLocalStorage(tls);
    
    for (i = th->threadIndex; i < lp->count; i += nthreads) {
        const char *p = lp->array[i];
        int ti;
        if (INCLUDE != includeExcludeOrSkip(i))
            continue;
        
        if (slowTestThreshold != 0) {
            ti = getClockMilliseconds();
        } else {
            ti = 0;
        }
        runTest(tls, p, i);
        if (slowTestThreshold != 0) {
            ti = getClockMilliseconds() - ti;
            if (ti >= slowTestThreshold)
                fprintf(stderr, "\n%s (%d ms)\n", p, ti);
        }
    }
    return NULL;
}

static char* composeZipFilename(const char* path)
{
    size_t length = strlen(path);
    char* zipfilename = (char*)malloc(length + 4 + 1); /* ".zip" + '\0' terminator */
    memcpy(zipfilename, path, length);
    memcpy(zipfilename + length, ".zip", 4 + 1);
    return zipfilename;
}

/* load ZipArchive from "<path>.zip" if present and valid. */
static BOOL zipLoaddir(ZipArchive *zip, const char* zippath)
{
    ZipError error = zipLoad(zip, zippath);
    if (error != ZIP_OK) {
        if (error != ZIP_ERR_NOT_FOUND)
            fprintf(stderr, "%s: %s (falling back to the directory)\n",
                    zippath, zipStrerror(error));
        return FALSE;
    }
    fprintf(stdout, "Using ZIP archive '%s' with %d files\n", zippath, zip->entry_count);
    /* NUL-terminating file contents is required for the current parsing code.
       It is possible since zip entries content have >1 byte suffix using
       the next entry ZipLocalHeader or the first ZipCentralHeader */
    for (int i = 0; i < zip->entry_count; i++) {
        size_t size;
        zipContent(zip->entries[i], &size)[size] = 0; /* NUL terminate in place */
    }
    return TRUE;
}

static void zipEnumerateTests(const char* path)
{
    char* zippath = composeZipFilename(path);
    if (useZip && zipLoaddir(&testZip, zippath)) {
        zipFtw(&testZip, addTestFile);
        sortTests();
    }
    else
        enumerateTests(path);
    free(zippath);
}

/* progress state for zip_pack's callback below */
typedef struct {
    const char *sourceDirectory;
    int64_t lastReportMilliseconds;
} ZipProgress;

static void zipProgress(ZipArchive* zip, void *opaque)
{
    ZipProgress *p = (ZipProgress*)opaque;
    int64_t now = getClockMilliseconds();
    /* refresh a one-line status at most every 500ms */
    if (now - p->lastReportMilliseconds >= 500) {
        p->lastReportMilliseconds = now;
        printf("\r%s: %d files packed", p->sourceDirectory, zip->entry_count);
        fflush(stdout);
    }
}

/* pack a directory tree into a stored zip, showing throttled progress */
static void zipPackDirectory(const char *sourceDirectory, const char *outZip)
{
    ZipArchive zip;
    ZipProgress p;
    ZipError error;
    p.sourceDirectory = sourceDirectory;
    p.lastReportMilliseconds = getClockMilliseconds();
    error = zipPack(&zip, sourceDirectory, outZip, zipProgress, &p);
    if (error != ZIP_OK) {
        fprintf(stderr, "\n%s: %s\n", outZip, zipStrerror(error));
        exit(1);
    }

    printf("\r%s: %d files -> %s\n", sourceDirectory, zip.entry_count, outZip);
}

void help(void)
{
    printf("run-test262 version " CONFIG_VERSION "\n"
           "usage: run-test262 [options] {-f file ... | [dir_list] [index range]}\n"
           "-h             help\n"
           "-a             run tests in strict and nostrict modes\n"
           "-m             print memory usage summary\n"
           "-n             use new style harness\n"
           "-N             run test prepared by test262-harness+eshost\n"
           "-s             run tests in strict mode, skip @nostrict tests\n"
           "-E             only run tests from the error file\n"
           "-C             use compact progress indicator\n"
           "-q             no progress indicator\n"
           "-t             show timings\n"
           "-u             update error file\n"
           "-v             verbose: output error messages\n"
           "-D duration    display tests taking more than 'duration' ms\n"
           "-T threads     number of parallel threads\n"
           "-c file        read configuration from 'file'\n"
           "-d dir         run all test files in directory tree 'dir'\n"
           "-e file        load the known errors from 'file'\n"
           "-f file        execute single test from 'file'\n"
           "-r file        set the report file name (default=none)\n"
           "-x file        exclude tests listed in 'file'\n"
           "-z             load test & harness files from config's <testdir>.zip & <harnessdir>.zip \n"
           "-Z             pack config's <testdir> & <harnessdir> into zip archives\n"
           "--no-can-block set [[CanBlock]] to false (Atomics.wait will throw)\n");
    exit(1);
}

char *getOptArgument(const char *option, char *argument)
{
    if (!argument) {
        fatal(2, "missing argument for option %s", option);
    }
    return argument;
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
    ThreadLocalStorage tlsS, *tls = &tlsS;
    int optind;
    BOOL isDirectoryList;
    BOOL onlyCheckErrors = FALSE;
    const char *filename;
    const char *ignore = "";
    BOOL isTest262Harness = FALSE;
    BOOL isModule = FALSE;
    BOOL canBlock = TRUE;
    BOOL countSkippedFeatures = FALSE;
    int enableProgress = -1;
    const char *configFilename = NULL;
    BOOL doPack = FALSE;
    clock_t clocks;
    
    palRuntime = JS_NewRuntime();
    if (!palRuntime)
        fatal(1, "JS_NewRuntime failure");
    pal = palRuntime->GetRuntimePal();

    initializeThreadLocalStorage(tls);
    pthread_mutex_init(&statsMutex, NULL);
    pthread_mutex_init(&errorListMutex, NULL);

#if !defined(_WIN32)
    /* Date tests assume California local time */
    setenv("TZ", "America/Los_Angeles", 1);
#endif

    optind = 1;
    while (optind < argumentCount) {
        char *argument = argumentValues[optind];
        if (*argument != '-')
            break;
        optind++;
        if (strstr("-c -d -e -x -f -r -E -D -T", argument))
            optind++;
        if (strstr("-d -f", argument))
            ignore = "testdir"; // run only the tests from -d or -f
    }

    /* cannot use getopt because we want to pass the command line to
       the script */
    optind = 1;
    isDirectoryList = TRUE;
    while (optind < argumentCount) {
        char *argument = argumentValues[optind];
        if (*argument != '-')
            break;
        optind++;
        if (stringEqual(argument, "-h")) {
            help();
        } else if (stringEqual(argument, "-m")) {
            dumpMemory++;
        } else if (stringEqual(argument, "-n")) {
            new_style++;
        } else if (stringEqual(argument, "-s")) {
            testMode = TEST_STRICT;
        } else if (stringEqual(argument, "-a")) {
            testMode = TEST_ALL;
        } else if (stringEqual(argument, "-t")) {
            showTimings++;
        } else if (stringEqual(argument, "-u")) {
            updateErrors++;
        } else if (stringEqual(argument, "-v")) {
            verbose++;
        } else if (stringEqual(argument, "-C")) {
            enableProgress = 1;
            compact = 1;
        } else if (stringEqual(argument, "-q")) {
            enableProgress = 0;
        } else if (stringEqual(argument, "-c")) {
            configFilename = getOptArgument(argument, argumentValues[optind++]);
        } else if (stringEqual(argument, "-d")) {
            enumerateTests(getOptArgument(argument, argumentValues[optind++]));
        } else if (stringEqual(argument, "-e")) {
            errorFilename = getOptArgument(argument, argumentValues[optind++]);
        } else if (stringEqual(argument, "-x")) {
            namelistLoad(&excludeList, getOptArgument(argument, argumentValues[optind++]));
        } else if (stringEqual(argument, "-Z")) {
            doPack = TRUE;
            useZip = TRUE;
        } else if (stringEqual(argument, "-z")) {
            useZip = TRUE;
        } else if (stringEqual(argument, "-f")) {
            isDirectoryList = FALSE;
        } else if (stringEqual(argument, "-r")) {
            reportFilename = getOptArgument(argument, argumentValues[optind++]);
        } else if (stringEqual(argument, "-E")) {
            onlyCheckErrors = TRUE;
        } else if (stringEqual(argument, "-D")) {
            slowTestThreshold = atoi(getOptArgument(argument, argumentValues[optind++]));
        } else if (stringEqual(argument, "-T")) {
            nthreads = atoi(getOptArgument(argument, argumentValues[optind++]));
        } else if (stringEqual(argument, "-N")) {
            isTest262Harness = TRUE;
        } else if (stringEqual(argument, "--module")) {
            isModule = TRUE;
        } else if (stringEqual(argument, "--no-can-block")) {
            canBlock = FALSE;
        } else if (stringEqual(argument, "--count_skipped_features")) {
            countSkippedFeatures = TRUE;
        } else {
            fatal(1, "unknown option: %s", argument);
            break;
        }
    }

    if (configFilename)
        loadConfig(configFilename, ignore);

    if (doPack) {
        /* pack the test & harness folders set by load_config() */
        if (testDirectory != NULL) {
            char* zippath = composeZipFilename(testDirectory);
            zipPackDirectory(testDirectory, zippath);
            free(zippath);
        }
        if (harnessDirectory != NULL) {
            char* zippath = composeZipFilename(harnessDirectory);
            zipPackDirectory(harnessDirectory, zippath);
            free(zippath);
        }
    }

    if (testDirectory != NULL)
        zipEnumerateTests(testDirectory);

    if (optind >= argumentCount && !testList.count)
        help();

    if (useZip) {
        char* zippath = composeZipFilename(harnessDirectory);
        zipLoaddir(&harnessZip, zippath);
        free(zippath);
    }

    if (isTest262Harness) {
        return runTest262HarnessTest(tls, argumentValues[optind], isModule, canBlock);
    }

    if (nthreads == 0) {
        nthreads = cpuCount();
        if (nthreads >= 8) {
            // minus one to not (over)commit the system completely
            nthreads--;
        }
    }
    nthreads = maximumInt(nthreads, 1);

    if (errorFilename) {
        errorFile = (char*)jsLoadFile(NULL, NULL, errorFilename);
        if (onlyCheckErrors && errorFile) {
            namelistFree(&testList);
            namelistAddFromErrorFile(&testList, errorFile);
        }
        if (updateErrors) {
            free(errorFile);
            errorFile = NULL;
        }
    }

    updateExcludeDirs();

    if (enableProgress < 0) {
#if defined(_WIN32)
        enableProgress = 1;
#else
        enableProgress = (isatty(STDERR_FILENO) != 0);
#endif
    }
    
    clocks = clock();

    if (countSkippedFeatures) {
        /* not storage efficient but it is simple */
        size_t size;
        size = sizeof(harnessSkipFeaturesCount[0]) * strlen(harnessSkipFeatures);
        harnessSkipFeaturesCount = (int*)malloc(size);
        memset(harnessSkipFeaturesCount, 0, size);
    }
    
    if (isDirectoryList) {
        RunTestDirThread *threads;
        int i;
        
        if (optind < argumentCount && !isdigit((unsigned char)argumentValues[optind][0])) {
            filename = argumentValues[optind++];
            namelistLoad(&testList, filename);
        }

        start_index = 0;
        stopIndex = -1;
        if (optind < argumentCount) {
            start_index = atoi(argumentValues[optind++]);
            if (optind < argumentCount) {
                stopIndex = atoi(argumentValues[optind++]);
            }
        }
        /* XXX: could reorder the report and the errors when nthreads > 1 */
        if (!reportFilename || stringEqual(reportFilename, "none") || nthreads > 1) {
            outfile = NULL;
        } else if (stringEqual(reportFilename, "-")) {
            outfile = stdout;
        } else {
            outfile = fopen(reportFilename, "wb");
            if (!outfile) {
                perrorExit(1, reportFilename);
            }
        }

        // exclude_dir_list has already been sorted by update_exclude_dirs()
        namelistSort(&testList, TRUE);
        namelistSort(&excludeList, TRUE);
        
        for (i = 0; i < testList.count; i++) {
            switch (includeExcludeOrSkip(i)) {
            case EXCLUDE:
                testExcluded++;
                break;
            case SKIP:
                testSkipped++;
                break;
            }
        }

        pthread_cond_init(&progressCondition, NULL);
        pthread_mutex_init(&progressMutex, NULL);
        if (enableProgress) {
            pthread_create(&progressThread, NULL, showProgress, NULL);
        }
        
        threads = (RunTestDirThread*)malloc(sizeof(threads[0]) * nthreads);
        for (i = 0; i < nthreads; i++) {
            RunTestDirThread *th = &threads[i];
            pthread_attr_t attribute;

            th->threadIndex = i;
            
            pthread_attr_init(&attribute);
            pthread_attr_setstacksize(&attribute, TEST262_STACK_SIZE);
            pthread_create(&th->tid, &attribute, runTestDirectoryList, th);
            pthread_attr_destroy(&attribute);
        }
        for (i = 0; i < nthreads; i++)
            pthread_join(threads[i].tid, NULL);
        free(threads);

        if (enableProgress) {
            pthread_mutex_lock(&progressMutex);
            progressExitRequest = TRUE;
            pthread_cond_signal(&progressCondition);
            pthread_mutex_unlock(&progressMutex);
            pthread_join(progressThread, NULL);
        }
        pthread_mutex_destroy(&progressMutex);
        pthread_cond_destroy(&progressCondition);

        if (outfile && outfile != stdout) {
            fclose(outfile);
            outfile = NULL;
        }
        /* useful to have the report at the end in case stdout and
           stderr are redirected to a single file */
        fflush(stdout); 
    } else {
        outfile = stdout;
        while (optind < argumentCount) {
            runTest(tls, argumentValues[optind++], -1);
        }
    }

    clocks = clock() - clocks;

    if (dumpMemory) {
        if (dumpMemory > 1 && statsCount > 1) {
            printf("\nMininum memory statistics for %s:\n\n", statsMinimumFilename);
            JS_DumpMemoryUsage(pal, &statsMinimum, NULL);
            printf("\nMaximum memory statistics for %s:\n\n", statsMaximumFilename);
            JS_DumpMemoryUsage(pal, &statsMaximum, NULL);
        }
        printf("\nAverage memory statistics for %d tests:\n\n", statsCount);
        JS_DumpMemoryUsage(pal, &statsAvg, NULL);
        printf("\n");
    }

    if (countSkippedFeatures) {
        size_t i, n, length = strlen(harnessSkipFeatures);
        BOOL disp = FALSE;
        int c;
        for(i = 0; i < length; i++) {
            if (harnessSkipFeaturesCount[i] != 0) {
                if (!disp) {
                    disp = TRUE;
                    printf("%-30s %7s\n", "SKIPPED FEATURE", "COUNT");
                }
                for(n = 0; n < 30; n++) {
                    c = harnessSkipFeatures[i + n];
                    if (isWordSep(c))
                        break;
                    putchar(c);
                }
                for(; n < 30; n++)
                    putchar(' ');
                printf(" %7d\n", harnessSkipFeaturesCount[i]);
            }
        }
        printf("\n");
    }
    
    if (isDirectoryList) {
        fprintf(stderr, "Result: %d/%d error%s",
                testFailed, testCount, testCount != 1 ? "s" : "");
        if (testExcluded)
            fprintf(stderr, ", %d excluded", testExcluded);
        if (testSkipped)
            fprintf(stderr, ", %d skipped", testSkipped);
        if (errorFile) {
            if (newErrors)
                fprintf(stderr, ", %d new", newErrors);
            if (changedErrors)
                fprintf(stderr, ", %d changed", changedErrors);
            if (fixedErrors)
                fprintf(stderr, ", %d fixed", fixedErrors);
        }
        fprintf(stderr, "\n");
        if (showTimings)
            fprintf(stderr, "Total user time: %.3fs (nthreads=%d)\n", (double)clocks / CLOCKS_PER_SEC, nthreads);
    }

    if (updateErrors) {
        FILE *errorOut = fopen(errorFilename, "w");
        int i;
        if (!errorOut) {
            perrorExit(1, errorFilename);
        }
        /* sort the error list so that its order does not depend on
           the thread scheduling */
        namelistSort(&errorList, FALSE);
        for (i = 0; i < errorList.count; i++) {
            fputs(errorList.array[i], errorOut);
        }
        fclose(errorOut);
    }

    namelistFree(&testList);
    namelistFree(&excludeList);
    namelistFree(&excludeDirectoryList);
    namelistFree(&errorList);
    free(harnessDirectory);
    free(testDirectory);
    free(harnessSkipFeatures);
    free(harnessSkipFeaturesCount);
    free(harnessFeatures);
    free(harnessExclude);
    free(errorFile);
    zipClose(&harnessZip);
    zipClose(&testZip);

    if (getenv("QJS_VMSTAT"))
        JS_VMDumpStats(palRuntime);
    palRuntime->FreeRuntime();

    /* Signal that the error file is out of date. */
    if (updateErrors) {
        return 0;
    } else {
        return newErrors || changedErrors || fixedErrors;
    }
}
