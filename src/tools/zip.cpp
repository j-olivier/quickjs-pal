/*
 * zip - pack test262/harness and test262/test into uncompressed (stored)
 * .zip archives, and read them back into memory
 *
 * Copyright (c) 2026 Julien Olivier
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

/*
 * Stored (uncompressed) .zip support used by run-test262. No zip/deflate
 * library needed, so CRC32 and the archive layout are implemented below.
 */
#include <stdlib.h>
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include <sys/stat.h>
#if !defined(_MSC_VER)
#include <ftw.h>
#endif
#if defined(_WIN32) && defined(_MSC_VER)
/* provide POSIX emulation for MSVC */
#include "libc/win32-compat.h"
#endif

#include "zip.h"

/* ucrt's <sys/stat.h> hides S_ISREG, like it does for S_ISDIR */
#ifndef S_ISREG
#define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
#endif

/* ---- stored .zip on-disk format (all fields little-endian) -------------- */

/* record signatures */
#define ZIP_LOCAL_SIG   0x04034b50u
#define ZIP_CENTRAL_SIG 0x02014b50u
#define ZIP_EOCD_SIG    0x06054b50u

/* version made by / needed to extract: 2.0 = store + long file names */
#define ZIP_VERSION     20

/* convert on-disk little-endian fields to host order; no-op on little-endian */
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
static uint16_t zipLe16(uint16_t v)
{
    return (uint16_t)((v << 8) | (v >> 8));
}

static uint32_t zipLe32(uint32_t v)
{
    return (v << 24) | ((v & 0xff00u) << 8) | ((v >> 8) & 0xff00u) | (v >> 24);
}
#else
static uint16_t zipLe16(uint16_t v) { return v; }
static uint32_t zipLe32(uint32_t v) { return v; }
#endif

/* on-disk records: packed, no padding, fields little-endian.
   ZipLocalHeader is public, declared in zip.h */
#pragma pack(push, 1)

/* central-directory header, one per indexed entry */
typedef struct {
    uint32_t sig;
    uint16_t versionMade;
    uint16_t versionNeed;
    uint16_t flags;
    uint16_t method;
    uint16_t modTime;
    uint16_t modDate;
    uint32_t crc;
    uint32_t compSize;
    uint32_t size;
    uint16_t name_len;
    uint16_t extra_len;
    uint16_t commentLength;
    uint16_t diskStart;
    uint16_t internalAttribute;
    uint32_t externalAttribute;
    uint32_t localOff;
} ZipCentralHeader;

/* end-of-central-directory record, once at the end of the archive */
typedef struct {
    uint32_t sig;
    uint16_t diskNumber;
    uint16_t cdDisk;
    uint16_t diskEntries;
    uint16_t totalEntries;
    uint32_t cdSize;
    uint32_t cdOffset;
    uint16_t commentLength;
} ZipEndOfCentralHeader;

#pragma pack(pop)

static_assert(sizeof(ZipLocalHeader) == 30, "ZipLocalHeader must be 30 bytes");
static_assert(sizeof(ZipCentralHeader) == 46, "ZipCentralHeader must be 46 bytes");
static_assert(sizeof(ZipEndOfCentralHeader) == 22, "ZipEndOfCentralHeader must be 22 bytes");

/* ---- CRC32 (zip/gzip/png polynomial 0xEDB88320) ---------------------- */

static uint32_t crc32Table[256];

static void crc32Initialize(void)
{
    uint32_t c;
    int n, k;

    for (n = 0; n < 256; n++) {
        c = (uint32_t)n;
        for (k = 0; k < 8; k++)
            c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        crc32Table[n] = c;
    }
}

static uint32_t crc32Buffer(const uint8_t *buffer, size_t length)
{
    uint32_t crc = 0xFFFFFFFFu;

    while (length--)
        crc = crc32Table[(crc ^ *buffer++) & 0xff] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

/* ---- MS-DOS date/time (used by the zip local/central headers) -------- */

static void dosDatetime(time_t t, uint16_t *dosTime, uint16_t *dosDate)
{
    struct tm *tm = localtime(&t);
    int year;

    if (!tm) {
        *dosTime = 0;
        *dosDate = (1 << 5) | 1; /* 1980-01-01 */
        return;
    }
    year = tm->tm_year + 1900;
    if (year < 1980)
        year = 1980;
    *dosDate = (uint16_t)(((year - 1980) << 9) | ((tm->tm_mon + 1) << 5) | tm->tm_mday);
    *dosTime = (uint16_t)((tm->tm_hour << 11) | (tm->tm_min << 5) | (tm->tm_sec / 2));
}

/* ---- zip writing -------------------------------------------------------- */

/* ftw() takes no user data, so zip_add_file uses this global state instead */
typedef struct {
    ZipArchive* zip;
    FILE *out;
    uint32_t offset;      /* byte offset of the next local record in `out` */
    uint8_t *cd;          /* central directory, built up here, written at the end */
    size_t cdSize, cdAllocate;
    uint8_t *buffer;         /* reusable read buffer, grows to the largest file */
    size_t bufferAllocate;
    ZipProgressFn progress; /* called once per file, or NULL */
    void *progressOpaque;
    ZipError error;         /* first error hit during the walk, or ZIP_OK */
} ZipWriter;

static ZipWriter gZw;

/* no-op once an error is pending, so the walk can run to its end */
static void writeOut(const void *data, size_t length)
{
    if (gZw.error != ZIP_OK)
        return;
    if (length && fwrite(data, 1, length, gZw.out) != length)
        gZw.error = ZIP_ERR_IO;
}

/* append bytes to the in-memory central directory, growing it as needed */
static void cdAppend(const void *data, size_t length)
{
    if (gZw.error != ZIP_OK)
        return;
    if (gZw.cdSize + length > gZw.cdAllocate) {
        size_t n = gZw.cdAllocate ? gZw.cdAllocate * 2 : 65536;
        uint8_t *nc;
        while (n < gZw.cdSize + length)
            n *= 2;
        nc = (uint8_t*)realloc(gZw.cd, n);
        if (!nc) {
            gZw.error = ZIP_ERR_NOMEM;
            return;
        }
        gZw.cd = nc;
        gZw.cdAllocate = n;
    }
    memcpy(gZw.cd + gZw.cdSize, data, length);
    gZw.cdSize += length;
}

/* read 'size' bytes of 'path' into g_zw.buf, growing it as needed */
static uint8_t *zipReadFile(const char *path, size_t size)
{
    FILE *f;
    uint8_t *nb;
    size_t need = size ? size : 1; /* keep the buffer non-NULL for empty files */

    f = fopen(path, "rb");
    if (!f) {
        gZw.error = (errno == ENOENT) ? ZIP_ERR_NOT_FOUND : ZIP_ERR_OPEN;
        return NULL;
    }
    if (need > gZw.bufferAllocate) {
        nb = (uint8_t*)realloc(gZw.buffer, need);
        if (!nb) {
            fclose(f);
            gZw.error = ZIP_ERR_NOMEM;
            return NULL;
        }
        gZw.buffer = nb;
        gZw.bufferAllocate = need;
    }
    if (size && fread(gZw.buffer, 1, size, f) != size) {
        fclose(f);
        gZw.error = ZIP_ERR_IO;
        return NULL;
    }
    fclose(f);
    return gZw.buffer;
}

/* write one file's local record, and queue its central-directory record */
static int zipAddFile(const char *path, const struct stat *st, int flag)
{
    time_t mtime = st->st_mtime;
    size_t size = (size_t)st->st_size;
    size_t name_len;
    uint8_t *data;
    uint32_t crc, offset;
    uint16_t dosTime, dosDate;
    ZipLocalHeader lh;
    ZipCentralHeader ch;

    if (flag != FTW_F || !S_ISREG(st->st_mode))
        return 0;

    name_len = strlen(path);
    data = zipReadFile(path, size);
    if (!data)
        return 1; /* stop the walk */
    crc = crc32Buffer(data, size);
    dosDatetime(mtime, &dosTime, &dosDate);
    offset = gZw.offset; /* byte offset of this file's local record */

    /* fill the local header, then write it, the name, and the file data */
    lh.sig = zipLe32(ZIP_LOCAL_SIG);
    lh.version = zipLe16(ZIP_VERSION);
    lh.flags = 0;
    lh.method = 0;   /* compression: store */
    lh.modTime = zipLe16(dosTime);
    lh.modDate = zipLe16(dosDate);
    lh.crc = zipLe32(crc);
    lh.compSize = zipLe32((uint32_t)size); /* compressed size == uncompressed */
    lh.size = zipLe32((uint32_t)size);
    lh.name_len = zipLe16((uint16_t)name_len);
    lh.extra_len = 0;

    writeOut(&lh, sizeof(lh));
    writeOut(path, name_len);
    writeOut(data, size);
    gZw.offset += (uint32_t)(sizeof(lh) + name_len + size);

    /* stash this file's central-directory record for zip_pack to write later */
    ch.sig = zipLe32(ZIP_CENTRAL_SIG);
    ch.versionMade = zipLe16(ZIP_VERSION);
    ch.versionNeed = zipLe16(ZIP_VERSION);
    ch.flags = 0;
    ch.method = 0; /* compression: store */
    ch.modTime = zipLe16(dosTime);
    ch.modDate = zipLe16(dosDate);
    ch.crc = zipLe32(crc);
    ch.compSize = zipLe32((uint32_t)size);
    ch.size = zipLe32((uint32_t)size);
    ch.name_len = zipLe16((uint16_t)name_len);
    ch.extra_len = 0;
    ch.commentLength = 0;
    ch.diskStart = 0;
    ch.internalAttribute = 0;
    ch.externalAttribute = 0;
    ch.localOff = zipLe32(offset);

    cdAppend(&ch, sizeof(ch));
    cdAppend(path, name_len);
    gZw.zip->entry_count++;

    /* update progress report */
    if (gZw.progress)
        gZw.progress(gZw.zip, gZw.progressOpaque);

    return gZw.error != ZIP_OK; /* nonzero stops the walk on the first error */
}

/* pack every file under src_dir into out_zip */
ZipError zipPack(ZipArchive* zip, const char *sourceDirectory, const char *outZip,
                  ZipProgressFn progress, void *opaque)
{
    uint32_t cdOffset;
    ZipEndOfCentralHeader eocd;
    ZipError error;

    crc32Initialize();
    memset(zip, 0, sizeof(*zip));
    memset(&gZw, 0, sizeof(gZw));
    gZw.zip = zip;
    gZw.progress = progress;
    gZw.progressOpaque = opaque;

    gZw.out = fopen(outZip, "wb");
    if (!gZw.out)
        return ZIP_ERR_OPEN;
    setvbuf(gZw.out, NULL, _IOFBF, 1 << 20); /* turns many small writes into few large ones */

    if (ftw(sourceDirectory, zipAddFile, 32) != 0 && gZw.error == ZIP_OK)
        gZw.error = ZIP_ERR_WALK; /* ftw itself failed, not one of our files */

    /* the central directory comes after all local records, in one block */
    cdOffset = gZw.offset;
    writeOut(gZw.cd, gZw.cdSize);

    eocd.sig = zipLe32(ZIP_EOCD_SIG);
    eocd.diskNumber = 0;
    eocd.cdDisk = 0;
    eocd.diskEntries = zipLe16((uint16_t)gZw.zip->entry_count);
    eocd.totalEntries = zipLe16((uint16_t)gZw.zip->entry_count);
    eocd.cdSize = zipLe32((uint32_t)gZw.cdSize);
    eocd.cdOffset = zipLe32(cdOffset);
    eocd.commentLength = 0;
    writeOut(&eocd, sizeof(eocd));

    fclose(gZw.out);
    gZw.out = NULL;
    free(gZw.cd);
    gZw.cd = NULL;
    gZw.cdSize = gZw.cdAllocate = 0;
    free(gZw.buffer);
    gZw.buffer = NULL;
    gZw.bufferAllocate = 0;

    error = gZw.error;
    gZw.error = ZIP_OK;
    if (error != ZIP_OK)
        remove(outZip); /* remove half-written archive */
    return error;
}

/* ---- zip reading -------------------------------------------------------- */

/* name bytes follow the local header in place; not NUL-terminated */
const char *zipFilename(const ZipLocalHeader *entry)
{
    return (const char *)(entry + 1);
}

/* comparison of two unterminated name buffers */
static int zipNameCompare(const char *a, uint32_t a_len, const char *b, uint32_t bLength)
{
    uint32_t n = a_len < bLength ? a_len : bLength;
    int cmp = n ? memcmp(a, b, n) : 0;
    return cmp ? cmp : (a_len > bLength) - (a_len < bLength);
}

static int zipHeaderCompare(const void *a, const void *b)
{
    const ZipLocalHeader *la = *(const ZipLocalHeader *const *)a;
    const ZipLocalHeader *lb = *(const ZipLocalHeader *const *)b;
    return zipNameCompare(zipFilename(la), zipLe16(la->name_len),
                         zipFilename(lb), zipLe16(lb->name_len));
}

#define FAIL(e) do { error = (e); goto fail; } while (0)

ZipError zipLoad(ZipArchive *zip, const char *path)
{
    uint8_t *p, *data;
    size_t off, size;
    const uint8_t *eocd;
    uint32_t cdOffset, count, i;
    FILE *f;
    long fsize;
    ZipError error;

    memset(zip, 0, sizeof(*zip));

    f = fopen(path, "rb");
    if (!f)
        return (errno == ENOENT) ? ZIP_ERR_NOT_FOUND : ZIP_ERR_OPEN;
    if (fseek(f, 0, SEEK_END) != 0 || (fsize = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return ZIP_ERR_IO;
    }
    size = (size_t)fsize;
    data = (uint8_t*)malloc(size ? size : 1); /* keep the buffer non-NULL for an empty file */
    if (!data) {
        fclose(f);
        return ZIP_ERR_NOMEM;
    }
    if (size && fread(data, 1, size, f) != size) {
        fclose(f);
        free(data);
        return ZIP_ERR_IO;
    }
    fclose(f);

    /* scan back for the end-of-central-directory signature */
    if (size < sizeof(ZipEndOfCentralHeader))
        FAIL(ZIP_ERR_NOT_ZIP);
    eocd = NULL;
    for (off = size - sizeof(ZipEndOfCentralHeader);; off--) {
        uint32_t sig;
        memcpy(&sig, data + off, sizeof(sig));
        if (zipLe32(sig) == ZIP_EOCD_SIG) {
            eocd = data + off;
            break;
        }
        if (off == 0)
            break;
    }
    if (!eocd)
        FAIL(ZIP_ERR_NOT_ZIP);

    count = zipLe16(((const ZipEndOfCentralHeader *)eocd)->totalEntries);
    cdOffset = zipLe32(((const ZipEndOfCentralHeader *)eocd)->cdOffset);

    /* the entry count is known from the EOCD, so size the table up front */
    zip->entries = count ? (const ZipLocalHeader **)malloc(count * sizeof(zip->entries[0])) : NULL;
    if (count && !zip->entries)
        FAIL(ZIP_ERR_NOMEM);
    zip->data = data;
    zip->size = size;
    zip->entry_count = 0;

    p = data + cdOffset;
    for (i = 0; i < count; i++) {
        const ZipCentralHeader *ch;
        const ZipLocalHeader *lhdr;
        uint32_t compMethod, entrySize, name_len, extra_len, commentLength;
        uint32_t localOff;
        const uint8_t *lh, *entryData;

        ch = (const ZipCentralHeader *)p;
        if (p + sizeof(*ch) > eocd || zipLe32(ch->sig) != ZIP_CENTRAL_SIG)
            FAIL(ZIP_ERR_BAD_ARCHIVE);

        compMethod = zipLe16(ch->method);
        entrySize  = zipLe32(ch->size); /* uncompressed size (== stored size) */
        name_len    = zipLe16(ch->name_len);
        extra_len   = zipLe16(ch->extra_len);
        commentLength = zipLe16(ch->commentLength);
        localOff   = zipLe32(ch->localOff);
        if (compMethod != 0)
            FAIL(ZIP_ERR_COMPRESSED);
        /* the record must end before the end-of-central-directory record */
        if (p + sizeof(*ch) + name_len + extra_len + commentLength > eocd)
            FAIL(ZIP_ERR_BAD_ARCHIVE);

        /* read name/extra lengths from the local header, not the central copy */
        lh = data + localOff;
        if (lh + sizeof(*lhdr) > data + cdOffset)
            FAIL(ZIP_ERR_BAD_ARCHIVE);
        lhdr = (const ZipLocalHeader *)lh;
        entryData = lh + sizeof(*lhdr) + zipLe16(lhdr->name_len) + zipLe16(lhdr->extra_len);
        if (entryData + entrySize > data + cdOffset)
            FAIL(ZIP_ERR_BAD_ARCHIVE);

        zip->entries[zip->entry_count++] = lhdr;

        p += sizeof(*ch) + name_len + extra_len + commentLength;
    }

    /* sort for binary-search lookups using zip_find() */
    if (zip->entry_count > 1)
        qsort(zip->entries, zip->entry_count, sizeof(zip->entries[0]), zipHeaderCompare);
    return ZIP_OK;

fail:
    free(zip->entries);
    free(data);
    memset(zip, 0, sizeof(*zip));
    return error;
}

#undef FAIL

void zipClose(ZipArchive *zip)
{
    free(zip->entries);
    free(zip->data);
}

const uint8_t *zipFind(const ZipArchive *zip, const char *filename, size_t *plen)
{
    uint32_t filenameLength = (uint32_t)strlen(filename);
    int lo, hi;

    for (lo = 0, hi = zip->entry_count; lo < hi;) {
        int m = lo + (hi - lo) / 2;
        const ZipLocalHeader *lhdr = zip->entries[m];
        uint32_t name_len = zipLe16(lhdr->name_len);
        int cmp = zipNameCompare(zipFilename(lhdr), name_len, filename, filenameLength);
        if (cmp < 0)
            lo = m + 1;
        else if (cmp > 0)
            hi = m;
        else {
            return zipContent(lhdr, plen);
        }
    }
    return NULL;
}

uint8_t* zipContent(const ZipLocalHeader *entry, size_t *plen)
{
    uint32_t name_len = zipLe16(entry->name_len);
    uint32_t extra_len = zipLe16(entry->extra_len);
    *plen = zipLe32(entry->size);
    return (uint8_t *)(zipFilename(entry) + name_len + extra_len);
}

/* like POSIX ftw(): 'filename' is only valid for the duration of the call */
void zipFtw(const ZipArchive *zip, ZipFtwFn callback)
{
    struct stat st;
    size_t filenameSize = 256;
    char *filename = (char*)malloc(filenameSize); /* NUL terminated buffer for the callback */
    int j;

    memset(&st, 0, sizeof(st));
    for (j = 0; j < zip->entry_count; j++) {
        const ZipLocalHeader *lhdr = zip->entries[j];
        uint32_t name_len = zipLe16(lhdr->name_len);

        if (name_len + 1 > filenameSize) {
            char *nb = (char*)realloc(filename, name_len + 1);
            if (!nb)
                break;
            filename = nb;
            filenameSize = name_len + 1;
        }
        memcpy(filename, zipFilename(lhdr), name_len);
        filename[name_len] = 0;

        st.st_size = zipLe32(lhdr->size);
        if (callback(filename, &st, 0))
            break;
    }
    free(filename);
}

int zipOwns(const ZipArchive *zip, const void *p)
{
    return (const uint8_t *)p >= zip->data && (const uint8_t *)p < zip->data + zip->size;
}

const char *zipStrerror(ZipError error)
{
    switch (error) {
    case ZIP_OK:              return "no error";
    case ZIP_ERR_NOT_FOUND:   return "file not found";
    case ZIP_ERR_OPEN:        return "cannot open file";
    case ZIP_ERR_IO:          return "read/write error";
    case ZIP_ERR_NOMEM:       return "out of memory";
    case ZIP_ERR_WALK:        return "cannot walk directory";
    case ZIP_ERR_NOT_ZIP:     return "not a zip file";
    case ZIP_ERR_BAD_ARCHIVE: return "malformed archive";
    case ZIP_ERR_COMPRESSED:  return "compressed entries not supported";
    }
    return "unknown error";
}
