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
#include "quickjs-libc-win32-compat.h"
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
static uint16_t zip_le16(uint16_t v)
{
    return (uint16_t)((v << 8) | (v >> 8));
}

static uint32_t zip_le32(uint32_t v)
{
    return (v << 24) | ((v & 0xff00u) << 8) | ((v >> 8) & 0xff00u) | (v >> 24);
}
#else
static uint16_t zip_le16(uint16_t v) { return v; }
static uint32_t zip_le32(uint32_t v) { return v; }
#endif

/* on-disk records: packed, no padding, fields little-endian.
   ZipLocalHeader is public, declared in zip.h */
#pragma pack(push, 1)

/* central-directory header, one per indexed entry */
typedef struct {
    uint32_t sig;
    uint16_t version_made;
    uint16_t version_need;
    uint16_t flags;
    uint16_t method;
    uint16_t mod_time;
    uint16_t mod_date;
    uint32_t crc;
    uint32_t comp_size;
    uint32_t size;
    uint16_t name_len;
    uint16_t extra_len;
    uint16_t comment_len;
    uint16_t disk_start;
    uint16_t internal_attr;
    uint32_t external_attr;
    uint32_t local_off;
} ZipCentralHeader;

/* end-of-central-directory record, once at the end of the archive */
typedef struct {
    uint32_t sig;
    uint16_t disk_num;
    uint16_t cd_disk;
    uint16_t disk_entries;
    uint16_t total_entries;
    uint32_t cd_size;
    uint32_t cd_offset;
    uint16_t comment_len;
} ZipEndOfCentralHeader;

#pragma pack(pop)

static_assert(sizeof(ZipLocalHeader) == 30, "ZipLocalHeader must be 30 bytes");
static_assert(sizeof(ZipCentralHeader) == 46, "ZipCentralHeader must be 46 bytes");
static_assert(sizeof(ZipEndOfCentralHeader) == 22, "ZipEndOfCentralHeader must be 22 bytes");

/* ---- CRC32 (zip/gzip/png polynomial 0xEDB88320) ---------------------- */

static uint32_t crc32_table[256];

static void crc32_init(void)
{
    uint32_t c;
    int n, k;

    for (n = 0; n < 256; n++) {
        c = (uint32_t)n;
        for (k = 0; k < 8; k++)
            c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        crc32_table[n] = c;
    }
}

static uint32_t crc32_buf(const uint8_t *buf, size_t len)
{
    uint32_t crc = 0xFFFFFFFFu;

    while (len--)
        crc = crc32_table[(crc ^ *buf++) & 0xff] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

/* ---- MS-DOS date/time (used by the zip local/central headers) -------- */

static void dos_datetime(time_t t, uint16_t *dos_time, uint16_t *dos_date)
{
    struct tm *tm = localtime(&t);
    int year;

    if (!tm) {
        *dos_time = 0;
        *dos_date = (1 << 5) | 1; /* 1980-01-01 */
        return;
    }
    year = tm->tm_year + 1900;
    if (year < 1980)
        year = 1980;
    *dos_date = (uint16_t)(((year - 1980) << 9) | ((tm->tm_mon + 1) << 5) | tm->tm_mday);
    *dos_time = (uint16_t)((tm->tm_hour << 11) | (tm->tm_min << 5) | (tm->tm_sec / 2));
}

/* ---- zip writing -------------------------------------------------------- */

/* ftw() takes no user data, so zip_add_file uses this global state instead */
typedef struct {
    ZipArchive* zip;
    FILE *out;
    uint32_t offset;      /* byte offset of the next local record in `out` */
    uint8_t *cd;          /* central directory, built up here, written at the end */
    size_t cd_size, cd_alloc;
    uint8_t *buf;         /* reusable read buffer, grows to the largest file */
    size_t buf_alloc;
    ZipProgressFn progress; /* called once per file, or NULL */
    void *progress_opaque;
    ZipError err;         /* first error hit during the walk, or ZIP_OK */
} ZipWriter;

static ZipWriter g_zw;

/* no-op once an error is pending, so the walk can run to its end */
static void write_out(const void *data, size_t len)
{
    if (g_zw.err != ZIP_OK)
        return;
    if (len && fwrite(data, 1, len, g_zw.out) != len)
        g_zw.err = ZIP_ERR_IO;
}

/* append bytes to the in-memory central directory, growing it as needed */
static void cd_append(const void *data, size_t len)
{
    if (g_zw.err != ZIP_OK)
        return;
    if (g_zw.cd_size + len > g_zw.cd_alloc) {
        size_t n = g_zw.cd_alloc ? g_zw.cd_alloc * 2 : 65536;
        uint8_t *nc;
        while (n < g_zw.cd_size + len)
            n *= 2;
        nc = (uint8_t*)realloc(g_zw.cd, n);
        if (!nc) {
            g_zw.err = ZIP_ERR_NOMEM;
            return;
        }
        g_zw.cd = nc;
        g_zw.cd_alloc = n;
    }
    memcpy(g_zw.cd + g_zw.cd_size, data, len);
    g_zw.cd_size += len;
}

/* read 'size' bytes of 'path' into g_zw.buf, growing it as needed */
static uint8_t *zip_read_file(const char *path, size_t size)
{
    FILE *f;
    uint8_t *nb;
    size_t need = size ? size : 1; /* keep the buffer non-NULL for empty files */

    f = fopen(path, "rb");
    if (!f) {
        g_zw.err = (errno == ENOENT) ? ZIP_ERR_NOT_FOUND : ZIP_ERR_OPEN;
        return NULL;
    }
    if (need > g_zw.buf_alloc) {
        nb = (uint8_t*)realloc(g_zw.buf, need);
        if (!nb) {
            fclose(f);
            g_zw.err = ZIP_ERR_NOMEM;
            return NULL;
        }
        g_zw.buf = nb;
        g_zw.buf_alloc = need;
    }
    if (size && fread(g_zw.buf, 1, size, f) != size) {
        fclose(f);
        g_zw.err = ZIP_ERR_IO;
        return NULL;
    }
    fclose(f);
    return g_zw.buf;
}

/* write one file's local record, and queue its central-directory record */
static int zip_add_file(const char *path, const struct stat *st, int flag)
{
    time_t mtime = st->st_mtime;
    size_t size = (size_t)st->st_size;
    size_t name_len;
    uint8_t *data;
    uint32_t crc, offset;
    uint16_t dos_time, dos_date;
    ZipLocalHeader lh;
    ZipCentralHeader ch;

    if (flag != FTW_F || !S_ISREG(st->st_mode))
        return 0;

    name_len = strlen(path);
    data = zip_read_file(path, size);
    if (!data)
        return 1; /* stop the walk */
    crc = crc32_buf(data, size);
    dos_datetime(mtime, &dos_time, &dos_date);
    offset = g_zw.offset; /* byte offset of this file's local record */

    /* fill the local header, then write it, the name, and the file data */
    lh.sig = zip_le32(ZIP_LOCAL_SIG);
    lh.version = zip_le16(ZIP_VERSION);
    lh.flags = 0;
    lh.method = 0;   /* compression: store */
    lh.mod_time = zip_le16(dos_time);
    lh.mod_date = zip_le16(dos_date);
    lh.crc = zip_le32(crc);
    lh.comp_size = zip_le32((uint32_t)size); /* compressed size == uncompressed */
    lh.size = zip_le32((uint32_t)size);
    lh.name_len = zip_le16((uint16_t)name_len);
    lh.extra_len = 0;

    write_out(&lh, sizeof(lh));
    write_out(path, name_len);
    write_out(data, size);
    g_zw.offset += (uint32_t)(sizeof(lh) + name_len + size);

    /* stash this file's central-directory record for zip_pack to write later */
    ch.sig = zip_le32(ZIP_CENTRAL_SIG);
    ch.version_made = zip_le16(ZIP_VERSION);
    ch.version_need = zip_le16(ZIP_VERSION);
    ch.flags = 0;
    ch.method = 0; /* compression: store */
    ch.mod_time = zip_le16(dos_time);
    ch.mod_date = zip_le16(dos_date);
    ch.crc = zip_le32(crc);
    ch.comp_size = zip_le32((uint32_t)size);
    ch.size = zip_le32((uint32_t)size);
    ch.name_len = zip_le16((uint16_t)name_len);
    ch.extra_len = 0;
    ch.comment_len = 0;
    ch.disk_start = 0;
    ch.internal_attr = 0;
    ch.external_attr = 0;
    ch.local_off = zip_le32(offset);

    cd_append(&ch, sizeof(ch));
    cd_append(path, name_len);
    g_zw.zip->entry_count++;

    /* update progress report */
    if (g_zw.progress)
        g_zw.progress(g_zw.zip, g_zw.progress_opaque);

    return g_zw.err != ZIP_OK; /* nonzero stops the walk on the first error */
}

/* pack every file under src_dir into out_zip */
ZipError zip_pack(ZipArchive* zip, const char *src_dir, const char *out_zip,
                  ZipProgressFn progress, void *opaque)
{
    uint32_t cd_offset;
    ZipEndOfCentralHeader eocd;
    ZipError err;

    crc32_init();
    memset(zip, 0, sizeof(*zip));
    memset(&g_zw, 0, sizeof(g_zw));
    g_zw.zip = zip;
    g_zw.progress = progress;
    g_zw.progress_opaque = opaque;

    g_zw.out = fopen(out_zip, "wb");
    if (!g_zw.out)
        return ZIP_ERR_OPEN;
    setvbuf(g_zw.out, NULL, _IOFBF, 1 << 20); /* turns many small writes into few large ones */

    if (ftw(src_dir, zip_add_file, 32) != 0 && g_zw.err == ZIP_OK)
        g_zw.err = ZIP_ERR_WALK; /* ftw itself failed, not one of our files */

    /* the central directory comes after all local records, in one block */
    cd_offset = g_zw.offset;
    write_out(g_zw.cd, g_zw.cd_size);

    eocd.sig = zip_le32(ZIP_EOCD_SIG);
    eocd.disk_num = 0;
    eocd.cd_disk = 0;
    eocd.disk_entries = zip_le16((uint16_t)g_zw.zip->entry_count);
    eocd.total_entries = zip_le16((uint16_t)g_zw.zip->entry_count);
    eocd.cd_size = zip_le32((uint32_t)g_zw.cd_size);
    eocd.cd_offset = zip_le32(cd_offset);
    eocd.comment_len = 0;
    write_out(&eocd, sizeof(eocd));

    fclose(g_zw.out);
    g_zw.out = NULL;
    free(g_zw.cd);
    g_zw.cd = NULL;
    g_zw.cd_size = g_zw.cd_alloc = 0;
    free(g_zw.buf);
    g_zw.buf = NULL;
    g_zw.buf_alloc = 0;

    err = g_zw.err;
    g_zw.err = ZIP_OK;
    if (err != ZIP_OK)
        remove(out_zip); /* remove half-written archive */
    return err;
}

/* ---- zip reading -------------------------------------------------------- */

/* name bytes follow the local header in place; not NUL-terminated */
const char *zip_filename(const ZipLocalHeader *entry)
{
    return (const char *)(entry + 1);
}

/* comparison of two unterminated name buffers */
static int zip_name_cmp(const char *a, uint32_t a_len, const char *b, uint32_t b_len)
{
    uint32_t n = a_len < b_len ? a_len : b_len;
    int cmp = n ? memcmp(a, b, n) : 0;
    return cmp ? cmp : (a_len > b_len) - (a_len < b_len);
}

static int zip_header_cmp(const void *a, const void *b)
{
    const ZipLocalHeader *la = *(const ZipLocalHeader *const *)a;
    const ZipLocalHeader *lb = *(const ZipLocalHeader *const *)b;
    return zip_name_cmp(zip_filename(la), zip_le16(la->name_len),
                         zip_filename(lb), zip_le16(lb->name_len));
}

#define FAIL(e) do { err = (e); goto fail; } while (0)

ZipError zip_load(ZipArchive *zip, const char *path)
{
    uint8_t *p, *data;
    size_t off, size;
    const uint8_t *eocd;
    uint32_t cd_offset, count, i;
    FILE *f;
    long fsize;
    ZipError err;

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
        if (zip_le32(sig) == ZIP_EOCD_SIG) {
            eocd = data + off;
            break;
        }
        if (off == 0)
            break;
    }
    if (!eocd)
        FAIL(ZIP_ERR_NOT_ZIP);

    count = zip_le16(((const ZipEndOfCentralHeader *)eocd)->total_entries);
    cd_offset = zip_le32(((const ZipEndOfCentralHeader *)eocd)->cd_offset);

    /* the entry count is known from the EOCD, so size the table up front */
    zip->entries = count ? (const ZipLocalHeader **)malloc(count * sizeof(zip->entries[0])) : NULL;
    if (count && !zip->entries)
        FAIL(ZIP_ERR_NOMEM);
    zip->data = data;
    zip->size = size;
    zip->entry_count = 0;

    p = data + cd_offset;
    for (i = 0; i < count; i++) {
        const ZipCentralHeader *ch;
        const ZipLocalHeader *lhdr;
        uint32_t comp_method, entry_size, name_len, extra_len, comment_len;
        uint32_t local_off;
        const uint8_t *lh, *entry_data;

        ch = (const ZipCentralHeader *)p;
        if (p + sizeof(*ch) > eocd || zip_le32(ch->sig) != ZIP_CENTRAL_SIG)
            FAIL(ZIP_ERR_BAD_ARCHIVE);

        comp_method = zip_le16(ch->method);
        entry_size  = zip_le32(ch->size); /* uncompressed size (== stored size) */
        name_len    = zip_le16(ch->name_len);
        extra_len   = zip_le16(ch->extra_len);
        comment_len = zip_le16(ch->comment_len);
        local_off   = zip_le32(ch->local_off);
        if (comp_method != 0)
            FAIL(ZIP_ERR_COMPRESSED);
        /* the record must end before the end-of-central-directory record */
        if (p + sizeof(*ch) + name_len + extra_len + comment_len > eocd)
            FAIL(ZIP_ERR_BAD_ARCHIVE);

        /* read name/extra lengths from the local header, not the central copy */
        lh = data + local_off;
        if (lh + sizeof(*lhdr) > data + cd_offset)
            FAIL(ZIP_ERR_BAD_ARCHIVE);
        lhdr = (const ZipLocalHeader *)lh;
        entry_data = lh + sizeof(*lhdr) + zip_le16(lhdr->name_len) + zip_le16(lhdr->extra_len);
        if (entry_data + entry_size > data + cd_offset)
            FAIL(ZIP_ERR_BAD_ARCHIVE);

        zip->entries[zip->entry_count++] = lhdr;

        p += sizeof(*ch) + name_len + extra_len + comment_len;
    }

    /* sort for binary-search lookups using zip_find() */
    if (zip->entry_count > 1)
        qsort(zip->entries, zip->entry_count, sizeof(zip->entries[0]), zip_header_cmp);
    return ZIP_OK;

fail:
    free(zip->entries);
    free(data);
    memset(zip, 0, sizeof(*zip));
    return err;
}

#undef FAIL

void zip_close(ZipArchive *zip)
{
    free(zip->entries);
    free(zip->data);
}

const uint8_t *zip_find(const ZipArchive *zip, const char *filename, size_t *plen)
{
    uint32_t filename_len = (uint32_t)strlen(filename);
    int lo, hi;

    for (lo = 0, hi = zip->entry_count; lo < hi;) {
        int m = lo + (hi - lo) / 2;
        const ZipLocalHeader *lhdr = zip->entries[m];
        uint32_t name_len = zip_le16(lhdr->name_len);
        int cmp = zip_name_cmp(zip_filename(lhdr), name_len, filename, filename_len);
        if (cmp < 0)
            lo = m + 1;
        else if (cmp > 0)
            hi = m;
        else {
            return zip_content(lhdr, plen);
        }
    }
    return NULL;
}

uint8_t* zip_content(const ZipLocalHeader *entry, size_t *plen)
{
    uint32_t name_len = zip_le16(entry->name_len);
    uint32_t extra_len = zip_le16(entry->extra_len);
    *plen = zip_le32(entry->size);
    return (uint8_t *)(zip_filename(entry) + name_len + extra_len);
}

/* like POSIX ftw(): 'filename' is only valid for the duration of the call */
void zip_ftw(const ZipArchive *zip, ZipFtwFn callback)
{
    struct stat st;
    size_t filename_size = 256;
    char *filename = (char*)malloc(filename_size); /* NUL terminated buffer for the callback */
    int j;

    memset(&st, 0, sizeof(st));
    for (j = 0; j < zip->entry_count; j++) {
        const ZipLocalHeader *lhdr = zip->entries[j];
        uint32_t name_len = zip_le16(lhdr->name_len);

        if (name_len + 1 > filename_size) {
            char *nb = (char*)realloc(filename, name_len + 1);
            if (!nb)
                break;
            filename = nb;
            filename_size = name_len + 1;
        }
        memcpy(filename, zip_filename(lhdr), name_len);
        filename[name_len] = 0;

        st.st_size = zip_le32(lhdr->size);
        if (callback(filename, &st, 0))
            break;
    }
    free(filename);
}

int zip_owns(const ZipArchive *zip, const void *p)
{
    return (const uint8_t *)p >= zip->data && (const uint8_t *)p < zip->data + zip->size;
}

const char *zip_strerror(ZipError err)
{
    switch (err) {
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
