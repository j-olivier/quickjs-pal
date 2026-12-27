/*
 * QuickJS libc host-binding PAL (process spawn/wait/kill)
 *
 * Copyright (c) 2026 Julien Olivier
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
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "util/cutils.h"
#include "libc/libc-pal.h"

#if defined(_WIN32)

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <windows.h>
#include <io.h>

/*----------------------------------------------------------------------*/
/* Maps a pid to its Windows HANDLE. */

typedef struct ProcEntry {
    DWORD pid;
    HANDLE handle;
    struct ProcEntry *next;
} ProcEntry;

static SRWLOCK procTableLock = SRWLOCK_INIT;
static ProcEntry *procTable;

static void procTableAdd(DWORD pid, HANDLE handle)
{
    ProcEntry *e = (ProcEntry*)malloc(sizeof(*e));
    if (!e) {
        /* out of memory: leak the handle */
        return;
    }
    e->pid = pid;
    e->handle = handle;
    AcquireSRWLockExclusive(&procTableLock);
    e->next = procTable;
    procTable = e;
    ReleaseSRWLockExclusive(&procTableLock);
}

/* look up the handle; does not remove the entry */
static HANDLE procTableFind(DWORD pid)
{
    ProcEntry *e;
    HANDLE h = NULL;

    AcquireSRWLockExclusive(&procTableLock);
    for (e = procTable; e; e = e->next) {
        if (e->pid == pid) {
            h = e->handle;
            break;
        }
    }
    ReleaseSRWLockExclusive(&procTableLock);
    return h;
}

static void procTableRemove(DWORD pid)
{
    ProcEntry **pp, *e;

    AcquireSRWLockExclusive(&procTableLock);
    for (pp = &procTable; (e = *pp) != NULL; pp = &e->next) {
        if (e->pid == pid) {
            *pp = e->next;
            free(e);
            break;
        }
    }
    ReleaseSRWLockExclusive(&procTableLock);
}

/*----------------------------------------------------------------------*/
/* command line / environment block construction */

/* Append arg to db, quoted for the Windows command line. */
static void win32AppendQuotedArgument(DynBuf *db, const char *argument)
{
    int needQuotes;
    const char *p;
    size_t backslashes;

    needQuotes = (*argument == '\0') || (strpbrk(argument, " \t\"") != NULL);
    if (!needQuotes) {
        dynamicBufferPutstr(db, argument);
        return;
    }
    dynamicBufferPutc(db, '"');
    for (p = argument; *p;) {
        backslashes = 0;
        while (*p == '\\') {
            backslashes++;
            p++;
        }
        if (*p == '"') {
            /* double the backslashes, then escape the quote */
            while (backslashes-- > 0) {
                dynamicBufferPutc(db, '\\');
                dynamicBufferPutc(db, '\\');
            }
            dynamicBufferPutc(db, '\\');
            dynamicBufferPutc(db, '"');
            p++;
        } else if (*p == '\0') {
            /* double the backslashes before the closing quote */
            while (backslashes-- > 0) {
                dynamicBufferPutc(db, '\\');
                dynamicBufferPutc(db, '\\');
            }
            break;
        } else {
            while (backslashes-- > 0)
                dynamicBufferPutc(db, '\\');
            dynamicBufferPutc(db, *p);
            p++;
        }
    }
    dynamicBufferPutc(db, '"');
}

static char *win32BuildCmdline(char *const argumentValues[])
{
    DynBuf db;
    int i;

    dynamicBufferInitialize(&db);
    for (i = 0; argumentValues[i]; i++) {
        if (i > 0)
            dynamicBufferPutc(&db, ' ');
        win32AppendQuotedArgument(&db, argumentValues[i]);
    }
    dynamicBufferPutc(&db, '\0');
    if (dynamicBufferError(&db)) {
        dynamicBufferFree(&db);
        return NULL;
    }
    return (char *)db.buffer;
}

static char *win32BuildEnvblock(char *const envp[])
{
    DynBuf db;
    int i;

    if (!envp)
        return NULL; /* NULL to CreateProcessA means "inherit" */
    dynamicBufferInitialize(&db);
    for (i = 0; envp[i]; i++) {
        dynamicBufferPutstr(&db, envp[i]);
        dynamicBufferPutc(&db, '\0');
    }
    dynamicBufferPutc(&db, '\0'); /* extra NUL: double-NUL terminates the block */
    if (dynamicBufferError(&db)) {
        dynamicBufferFree(&db);
        return NULL;
    }
    return (char *)db.buffer;
}

/*----------------------------------------------------------------------*/

int jspal_process_spawn(JSPal *opaque, const char *file,
                               char *const argumentValues[], char *const envp[],
                               const char *cwd, const int stdFds[3],
                               int usePath, uint32_t uid, uint32_t gid,
                               int *outPid)
{
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char *cmdline, *envblock = NULL;
    const char *app;
    BOOL ok;

    (void)opaque;
    (void)uid; /* no Windows equivalent */
    (void)gid; /* no Windows equivalent */

    cmdline = win32BuildCmdline(argumentValues);
    if (!cmdline)
        return -ENOMEM;
    if (envp) {
        envblock = win32BuildEnvblock(envp);
        if (!envblock) {
            free(cmdline);
            return -ENOMEM;
        }
    }

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = (HANDLE)_get_osfhandle(stdFds[0]);
    si.hStdOutput = (HANDLE)_get_osfhandle(stdFds[1]);
    si.hStdError = (HANDLE)_get_osfhandle(stdFds[2]);

    /* use_path: search PATH; else run the exact path. */
    app = file ? file : argumentValues[0];
    ok = CreateProcessA(usePath ? NULL : app, cmdline, NULL, NULL,
                         /* bInheritHandles */ TRUE, 0, envblock, cwd,
                         &si, &pi);
    free(cmdline);
    free(envblock);
    if (!ok)
        return -EIO; /* GetLastError() doesn't map cleanly to errno */
    CloseHandle(pi.hThread);
    procTableAdd(pi.dwProcessId, pi.hProcess);
    *outPid = (int)pi.dwProcessId;
    return 0;
}

int jspal_process_wait(JSPal *opaque, int pid, int options, int *pstatus)
{
    HANDLE h;
    DWORD wr, exitCode;
    int owned;

    (void)opaque;

    h = procTableFind((DWORD)pid);
    owned = (h != NULL);
    if (!owned) {
        h = OpenProcess(PROCESS_QUERY_INFORMATION | SYNCHRONIZE, FALSE, (DWORD)pid);
        if (!h)
            return -ESRCH;
    }
    wr = WaitForSingleObject(h, (options & JS_LIBC_WNOHANG) ? 0 : INFINITE);
    if (wr == WAIT_TIMEOUT) {
        if (!owned)
            CloseHandle(h);
        return 0;
    }
    if (wr != WAIT_OBJECT_0) {
        if (!owned)
            CloseHandle(h);
        return -EINVAL;
    }
    if (!GetExitCodeProcess(h, &exitCode))
        exitCode = (DWORD)-1;
    *pstatus = (int)((exitCode & 0xff) << 8);
    if (owned)
        procTableRemove((DWORD)pid);
    CloseHandle(h);
    return pid;
}

int jspal_process_kill(JSPal *opaque, int pid, int sig)
{
    HANDLE h;
    int owned;
    BOOL ok;

    (void)opaque;
    (void)sig; /* no Windows equivalent of arbitrary signal delivery */

    h = procTableFind((DWORD)pid);
    owned = (h != NULL);
    if (!owned) {
        h = OpenProcess(PROCESS_TERMINATE, FALSE, (DWORD)pid);
        if (!h)
            return -ESRCH;
    }
    ok = TerminateProcess(h, 1);
    if (!owned)
        CloseHandle(h);
    return ok ? 0 : -EINVAL;
}

#else /* !_WIN32 */

#include <limits.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#if !defined(PATH_MAX)
#define PATH_MAX 4096
#endif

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
    for (p = path; p != NULL; p = p_next) {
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

        switch (errno) {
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

int jspal_process_spawn(JSPal *opaque, const char *file,
                               char *const argumentValues[], char *const envp[],
                               const char *cwd, const int stdFds[3],
                               int usePath, uint32_t uid, uint32_t gid,
                               int *outPid)
{
    int pid, i;

    (void)opaque;

    pid = fork();
    if (pid < 0)
        return -errno;
    if (pid == 0) {
        /* child */
        for (i = 0; i < 3; i++) {
            if (stdFds[i] != i) {
                if (dup2(stdFds[i], i) < 0)
                    _exit(127);
            }
        }
#if defined(HAVE_CLOSEFROM)
        /* closefrom() is not available everywhere (e.g. musl, macOS). */
        closefrom(3);
#else
        {
            /* Close the file handles manually, limit to 1024 to avoid
               costly loop on linux Alpine where sysconf(_SC_OPEN_MAX)
               returns a huge value 1048576.
               Patch inspired by nicolas-duteil-nova. See also:
               https://stackoverflow.com/questions/73229353/
               https://stackoverflow.com/questions/899038/#918469
             */
            int functionDefinitionMaximum = minimumInt(sysconf(_SC_OPEN_MAX), 1024);
            for (i = 3; i < functionDefinitionMaximum; i++)
                close(i);
        }
#endif
        if (cwd) {
            if (chdir(cwd) < 0)
                _exit(127);
        }
        if (gid != (uint32_t)-1) {
            if (setgid(gid) < 0)
                _exit(127);
        }
        if (uid != (uint32_t)-1) {
            if (setuid(uid) < 0)
                _exit(127);
        }
        if (!file)
            file = argumentValues[0];
        if (usePath)
            myExecvpe(file, (char **)argumentValues, (char **)envp);
        else
            execve(file, (char *const *)argumentValues, (char *const *)envp);
        _exit(127);
    }
    *outPid = pid;
    return 0;
}

int jspal_process_wait(JSPal *opaque, int pid, int options, int *pstatus)
{
    int returnValue;

    (void)opaque;
    returnValue = waitpid(pid, pstatus, options);
    if (returnValue < 0)
        return -errno;
    return returnValue;
}

int jspal_process_kill(JSPal *opaque, int pid, int sig)
{
    (void)opaque;
    if (kill(pid, sig) < 0)
        return -errno;
    return 0;
}

#endif /* !_WIN32 */
