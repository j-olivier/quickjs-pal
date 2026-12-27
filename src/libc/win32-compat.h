/*
 * QuickJS libc host-binding: ucrt POSIX-name compatibility shim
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
#ifndef QUICKJS_LIBC_WIN32_COMPAT_H
#define QUICKJS_LIBC_WIN32_COMPAT_H

#include <io.h>
#include <direct.h>
#include <process.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/utime.h>

typedef long ssize_t;

#ifndef S_IFMT
#define S_IFMT _S_IFMT
#endif
#ifndef S_IFDIR
#define S_IFDIR _S_IFDIR
#endif
#ifndef S_IFCHR
#define S_IFCHR _S_IFCHR
#endif
#ifndef S_IFREG
#define S_IFREG _S_IFREG
#endif
#ifndef S_IFIFO
#define S_IFIFO _S_IFIFO
#endif
#ifndef S_IFBLK
#define S_IFBLK 0x6000
#endif
#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)
#endif

#define popen  _popen
#define pclose _pclose

#define access _access
#ifndef R_OK
#define R_OK 4
#endif
#ifndef W_OK
#define W_OK 2
#endif
#ifndef X_OK
#define X_OK 0 /* ucrt has no "executable" bit; treat X_OK as F_OK */
#endif
#ifndef F_OK
#define F_OK 0
#endif

#define isatty  _isatty
#define fileno  _fileno
#define unlink  _unlink
#define dup     _dup
#define dup2    _dup2
#define getpid  _getpid
#define getcwd  _getcwd
#define chdir   _chdir
#define mkdir(path) _mkdir(path)

/*----------------------------------------------------------------------*/
/* dirent.h emulation, backed by FindFirstFileA/FindNextFileA */

struct dirent {
    char d_name[260 /* MAX_PATH */];
};

typedef struct DIR {
    struct _finddata_t fdata;
    intptr_t handle;
    int first;
    struct dirent ent;
} DIR;

static inline DIR *opendir(const char *name)
{
    DIR *d;
    char pattern[260 + 2];
    size_t length;

    d = (DIR *)malloc(sizeof(DIR));
    if (!d)
        return NULL;
    length = strlen(name);
    if (length + 3 > sizeof(pattern)) {
        free(d);
        return NULL;
    }
    memcpy(pattern, name, length);
    if (length > 0 && pattern[length - 1] != '/' && pattern[length - 1] != '\\')
        pattern[length++] = '/';
    pattern[length++] = '*';
    pattern[length] = '\0';
    d->handle = _findfirst(pattern, &d->fdata);
    if (d->handle == -1) {
        free(d);
        return NULL;
    }
    d->first = 1;
    return d;
}

static inline struct dirent *readdir(DIR *d)
{
    if (!d->first) {
        if (_findnext(d->handle, &d->fdata) != 0)
            return NULL;
    }
    d->first = 0;
    strncpy(d->ent.d_name, d->fdata.name, sizeof(d->ent.d_name) - 1);
    d->ent.d_name[sizeof(d->ent.d_name) - 1] = '\0';
    return &d->ent;
}

static inline int closedir(DIR *d)
{
    int returnValue = 0;
    if (d->handle != -1)
        returnValue = _findclose(d->handle);
    free(d);
    return returnValue;
}

/*----------------------------------------------------------------------*/
/* ftw.h emulation, backed by the opendir/readdir/stat above. */

#ifndef FTW_F
#define FTW_F 0
#endif
#ifndef FTW_D
#define FTW_D 1
#endif

static inline int ftw(const char *dir, int (*function)(const char *, const struct stat *, int),
                       int nopenfd)
{
    DIR *d;
    struct dirent *ent;
    char path[1024];
    struct stat st;
    int returnValue;

    d = opendir(dir);
    if (!d)
        return -1;
    while ((ent = readdir(d)) != NULL) {
        if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, ".."))
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
        if (stat(path, &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode)) {
            returnValue = function(path, &st, FTW_D);
            if (returnValue) {
                closedir(d);
                return returnValue;
            }
            returnValue = ftw(path, function, nopenfd);
            if (returnValue) {
                closedir(d);
                return returnValue;
            }
        } else {
            returnValue = function(path, &st, FTW_F);
            if (returnValue) {
                closedir(d);
                return returnValue;
            }
        }
    }
    closedir(d);
    return 0;
}

#endif /* QUICKJS_LIBC_WIN32_COMPAT_H */
