/*
 * zip - stored (uncompressed) .zip support shared by run-test262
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
#ifndef ZIP_H
#define ZIP_H

#include <stddef.h>
#include <stdint.h>

/* error codes for zip_pack / zip_load */
typedef enum {
    ZIP_OK = 0,
    ZIP_ERR_NOT_FOUND,   /* file not found */
    ZIP_ERR_OPEN,        /* cannot open file */
    ZIP_ERR_IO,          /* read/write error */
    ZIP_ERR_NOMEM,       /* out of memory */
    ZIP_ERR_WALK,        /* cannot walk directory */
    ZIP_ERR_NOT_ZIP,     /* not a zip file */
    ZIP_ERR_BAD_ARCHIVE, /* malformed archive */
    ZIP_ERR_COMPRESSED,  /* compressed entries not supported */
} ZipError;

/* text for an error code */
const char *zipStrerror(ZipError error);

/* local file header, precedes each entry's data in the archive buffer.
   Packed, little-endian fields, as stored on disk. */
#pragma pack(push, 1)
typedef struct {
    uint32_t sig;
    uint16_t version;
    uint16_t flags;
    uint16_t method;
    uint16_t modTime;
    uint16_t modDate;
    uint32_t crc;
    uint32_t compSize;
    uint32_t size;
    uint16_t name_len;
    uint16_t extra_len;
} ZipLocalHeader;
#pragma pack(pop)

/* an archive loaded fully into memory */
typedef struct {
    uint8_t *data;    /* whole zip archive buffer, freed by zip_close() */
    size_t size;
    const ZipLocalHeader **entries; /* pointers to local headers in 'data' */
    int entry_count;
} ZipArchive;

/* progress callback, called once per packed file; may be NULL */
typedef void (*ZipProgressFn)(ZipArchive* zip, void *opaque);

/* pack src_dir into out_zip. Returns ZIP_OK or an error (partial archive
   removed). On progress & success 'zip' gets 'entry_count' only. */
ZipError zipPack(ZipArchive* zip, const char *sourceDirectory, const char *outZip,
                  ZipProgressFn progress, void *opaque);

/* load the zip archive at 'path'. */
ZipError zipLoad(ZipArchive *zip, const char *path);

/* free the archive's data buffer and entries */
void zipClose(ZipArchive *zip);

/* find 'filename', set *plen and return its data, or NULL. The data must
   not be freed: it points into the archive buffer owned by 'zip'. */
const uint8_t *zipFind(const ZipArchive *zip, const char *filename, size_t *plen);
const char *zipFilename(const ZipLocalHeader *entry);
uint8_t* zipContent(const ZipLocalHeader *entry, size_t *plen);

/* ftw() equivalent for zip archive. Only stat.st_size is set. */
typedef int (*ZipFtwFn)(const char *filename, const struct stat *pointer, int flag);
void zipFtw(const ZipArchive *zip, ZipFtwFn callback);

/* TRUE if 'p' points into the archive data buffer */
int zipOwns(const ZipArchive *zip, const void *p);

#endif /* ZIP_H */
