/*
 * Generation of Unicode tables
 *
 * Copyright (c) 2017-2018 Fabrice Bellard
 * Copyright (c) 2017-2018 Charlie Gordon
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
#include <time.h>

#include "util/cutils.h"

uint32_t totalTables;
uint32_t totalTableBytes;
uint32_t totalIndex;
uint32_t totalIndexBytes;

/* define it to be able to test unicode.c */
//#define USE_TEST
/* profile tests */
//#define PROFILE

//#define DUMP_CASE_CONV_TABLE
//#define DUMP_TABLE_SIZE
//#define DUMP_CC_TABLE
//#define DUMP_DECOMP_TABLE
//#define DUMP_CASE_FOLDING_SPECIAL_CASES

/* Ideas:
   - Generalize run length encoding + index for all tables
   - remove redundant tables for ID_start, ID_continue, Case_Ignorable, Cased

   Case conversion:
   - use a single entry for consecutive U/LF runs
   - allow EXT runs of length > 1

   Decomposition:
   - Greek lower case (+1f10/1f10) ?
   - allow holes in B runs
   - suppress more upper / lower case redundancy
*/

#ifdef USE_TEST
#include "unicode/libunicode.cpp"
#endif

#define CHARCODE_MAX 0x10ffff
#define CC_LEN_MAX 3

void *mallocz(size_t size)
{
    void *pointer;
    pointer = malloc(size);
    memset(pointer, 0, size);
    return pointer;
}

const char *get_field(const char *p, int n)
{
    int i;
    for(i = 0; i < n; i++) {
        while (*p != ';' && *p != '\0')
            p++;
        if (*p == '\0')
            return NULL;
        p++;
    }
    return p;
}

const char *getFieldBuffer(char *buffer, size_t buf_size, const char *p, int n)
{
    char *q;
    p = get_field(p, n);
    q = buffer;
    while (*p != ';' && *p != '\0') {
        if ((q - buffer) < buf_size - 1)
            *q++ = *p;
        p++;
    }
    *q = '\0';
    return buffer;
}

void addChar(int **pbuf, int *psize, int *plen, int c)
{
    int length, size, *buffer;
    buffer = *pbuf;
    size = *psize;
    length = *plen;
    if (length >= size) {
        size = *psize;
        size = maximumInt(length + 1, size * 3 / 2);
        buffer = realloc(buffer, sizeof(buffer[0]) * size);
        *pbuf = buffer;
        *psize = size;
    }
    buffer[length++] = c;
    *plen = length;
}

int *getFieldString(int *plen, const char *str, int n)
{
    const char *p;
    int *buffer, length, size;
    p = get_field(str, n);
    if (!p) {
        *plen = 0;
        return NULL;
    }
    length = 0;
    size = 0;
    buffer = NULL;
    for(;;) {
        while (isspace(*p))
            p++;
        if (!isxdigit(*p))
            break;
        addChar(&buffer, &size, &length, strtoul(p, (char **)&p, 16));
    }
    *plen = length;
    return buffer;
}

char *get_line(char *buffer, int buf_size, FILE *f)
{
    int length;
    if (!fgets(buffer, buf_size, f))
        return NULL;
    length = strlen(buffer);
    if (length > 0 && buffer[length - 1] == '\n')
        buffer[length - 1] = '\0';
    return buffer;
}

typedef struct REString {
    struct REString *next;
    uint32_t hash;
    uint32_t length;
    uint32_t flags;
    uint32_t buffer[];
} REString;

typedef struct {
    uint32_t nStrings;
    uint32_t hashSize;
    int hashBits;
    REString **hash_table;
} REStringList;

static uint32_t reStringHash(int length, const uint32_t *buffer)
{
    int i;
    uint32_t h;
    h = 1;
    for(i = 0; i < length; i++)
        h = h * 263 + buffer[i];
    return h * 0x61C88647;
}

static void reStringListInitialize(REStringList *s)
{
    s->nStrings = 0;
    s->hashSize = 0;
    s->hashBits = 0;
    s->hash_table = NULL;
}

static  __maybe_unused void reStringListFree(REStringList *s)
{
    REString *p, *p_next;
    int i;
    for(i = 0; i < s->hashSize; i++) {
        for(p = s->hash_table[i]; p != NULL; p = p_next) {
            p_next = p->next;
            free(p);
        }
    }
    free(s->hash_table);
}

static void lrePrintChar(int c, BOOL isRange)
{
    if (c == '\'' || c == '\\' ||
        (isRange && (c == '-' || c == ']'))) {
        printf("\\%c", c);
    } else if (c >= ' ' && c <= 126) {
        printf("%c", c);
    } else {
        printf("\\u{%04x}", c);
    }
}

static __maybe_unused void reStringListDump(const char *str, const REStringList *s)
{
    REString *p;
    int i, j, k;

    printf("%s:\n", str);
    
    j = 0;
    for(i = 0; i < s->hashSize; i++) {
        for(p = s->hash_table[i]; p != NULL; p = p->next) {
            printf("  %d/%d: '", j, s->nStrings);
            for(k = 0; k < p->length; k++) {
                lrePrintChar(p->buffer[k], FALSE);
            }
            printf("'\n");
            j++;
        }
    }
}

static REString *reStringFind2(REStringList *s, int length, const uint32_t *buffer,
                                 uint32_t h0, BOOL add_flag)
{
    uint32_t h = 0; /* avoid warning */
    REString *p;
    if (s->nStrings != 0) {
        h = h0 >> (32 - s->hashBits);
        for(p = s->hash_table[h]; p != NULL; p = p->next) {
            if (p->hash == h0 && p->length == length &&
                !memcmp(p->buffer, buffer, length * sizeof(buffer[0]))) {
                return p;
            }
        }
    }
    /* not found */
    if (!add_flag)
        return NULL;
    /* increase the size of the hash table if needed */
    if (unlikely((s->nStrings + 1) > s->hashSize)) {
        REString **newHashTable, *p_next;
        int newHashBits, i;
        uint32_t newHashSize;
        newHashBits = maximumInt(s->hashBits + 1, 4);
        newHashSize = 1 << newHashBits;
        newHashTable = malloc(sizeof(newHashTable[0]) * newHashSize);
        if (!newHashTable)
            return NULL;
        memset(newHashTable, 0, sizeof(newHashTable[0]) * newHashSize);
        for(i = 0; i < s->hashSize; i++) {
            for(p = s->hash_table[i]; p != NULL; p = p_next) {
                p_next = p->next;
                h = p->hash >> (32 - newHashBits);
                p->next = newHashTable[h];
                newHashTable[h] = p;
            }
        }
        free(s->hash_table);
        s->hashBits = newHashBits;
        s->hashSize = newHashSize;
        s->hash_table = newHashTable;
        h = h0 >> (32 - s->hashBits);
    }

    p = malloc(sizeof(REString) + length * sizeof(buffer[0]));
    if (!p)
        return NULL;
    p->next = s->hash_table[h];
    s->hash_table[h] = p;
    s->nStrings++;
    p->hash = h0;
    p->length = length;
    p->flags = 0;
    memcpy(p->buffer, buffer, sizeof(buffer[0]) * length);
    return p;
}

static REString *reStringFind(REStringList *s, int length, const uint32_t *buffer,
                                BOOL add_flag)
{
    uint32_t h0;
    h0 = reStringHash(length, buffer);
    return reStringFind2(s, length, buffer, h0, add_flag);
}

static void reStringAdd(REStringList *s, int length, const uint32_t *buffer)
{
    reStringFind(s, length, buffer, TRUE);
}

#define UNICODE_GENERAL_CATEGORY

typedef enum {
#define DEF(id, str) GCAT_ ## id,
#include "unicode/unicode_gen_def.h"
#undef DEF
    GCAT_COUNT,
} UnicodeGCEnum1;

static const char *unicodeGcName[] = {
#define DEF(id, str) #id,
#include "unicode/unicode_gen_def.h"
#undef DEF
};

static const char *unicodeGcShortName[] = {
#define DEF(id, str) str,
#include "unicode/unicode_gen_def.h"
#undef DEF
};

#undef UNICODE_GENERAL_CATEGORY

#define UNICODE_SCRIPT

typedef enum {
#define DEF(id, str) SCRIPT_ ## id,
#include "unicode/unicode_gen_def.h"
#undef DEF
    SCRIPT_COUNT,
} UnicodeScriptEnum1;

static const char *unicodeScriptName[] = {
#define DEF(id, str) #id,
#include "unicode/unicode_gen_def.h"
#undef DEF
};

const char *unicodeScriptShortName[] = {
#define DEF(id, str) str,
#include "unicode/unicode_gen_def.h"
#undef DEF
};

#undef UNICODE_SCRIPT

#define UNICODE_PROP_LIST

typedef enum {
#define DEF(id, str) PROP_ ## id,
#include "unicode/unicode_gen_def.h"
#undef DEF
    PROP_COUNT,
} UnicodePropEnum1;

static const char *unicodePropertyName[] = {
#define DEF(id, str) #id,
#include "unicode/unicode_gen_def.h"
#undef DEF
};

static const char *unicodePropertyShortName[] = {
#define DEF(id, str) str,
#include "unicode/unicode_gen_def.h"
#undef DEF
};

#undef UNICODE_PROP_LIST

#define UNICODE_SEQUENCE_PROP_LIST

typedef enum {
#define DEF(id) SEQUENCE_PROP_ ## id,
#include "unicode/unicode_gen_def.h"
#undef DEF
    SEQUENCE_PROP_COUNT,
} UnicodeSequencePropEnum1;

static const char *unicodeSequencePropertyName[] = {
#define DEF(id) #id,
#include "unicode/unicode_gen_def.h"
#undef DEF
};

#undef UNICODE_SEQUENCE_PROP_LIST

typedef struct {
    /* case conv */
    uint8_t uLength;
    uint8_t l_len;
    uint8_t fLength;
    int uData[CC_LEN_MAX]; /* to upper case */
    int lData[CC_LEN_MAX]; /* to lower case */
    int f_data[CC_LEN_MAX]; /* to case folding */

    uint8_t combiningClass;
    uint8_t isCompat:1;
    uint8_t isExcluded:1;
    uint8_t generalCategory;
    uint8_t script;
    uint8_t scriptExtensionLength;
    uint8_t *scriptExtension;
    uint32_t propertyBitmapTable[3];
    /* decomposition */
    int decompLength;
    int *decompData;
} CCInfo;

typedef struct {
    int count;
    int size;
    int *tab;
} UnicodeSequenceProperties;

CCInfo *unicodeDb;
REStringList rgiEmojiZwjSequence;
DynBuf rgiEmojiTagSequence;

int findName(const char **tab, int tableLength, const char *name)
{
    int i, length, name_len;
    const char *p, *r;

    name_len = strlen(name);
    for(i = 0; i < tableLength; i++) {
        p = tab[i];
        for(;;) {
            r = strchr(p, ',');
            if (!r)
                length = strlen(p);
            else
                length = r - p;
            if (length == name_len && memcmp(p, name, length) == 0)
                return i;
            if (!r)
                break;
            p = r + 1;
        }
    }
    return -1;
}

static BOOL getProperty(uint32_t c, int propertyIndex)
{
    return (unicodeDb[c].propertyBitmapTable[propertyIndex >> 5] >> (propertyIndex & 0x1f)) & 1;
}

static void setProperty(uint32_t c, int propertyIndex, int value)
{
    uint32_t mask;
    mask = 1U << (propertyIndex & 0x1f);
    if (value)
        unicodeDb[c].propertyBitmapTable[propertyIndex >> 5] |= mask;
    else
        unicodeDb[c].propertyBitmapTable[propertyIndex >> 5]  &= ~mask;
}

void parseUnicodeData(const char *filename)
{
    FILE *f;
    char line[1024];
    char buf1[256];
    const char *p;
    int code, lc, uc, lastCode;
    CCInfo *ci, *tab = unicodeDb;

    f = fopen(filename, "rb");
    if (!f) {
        perror(filename);
        exit(1);
    }

    lastCode = 0;
    for(;;) {
        if (!get_line(line, sizeof(line), f))
            break;
        p = line;
        while (isspace(*p))
            p++;
        if (*p == '#')
            continue;

        p = get_field(line, 0);
        if (!p)
            continue;
        code = strtoul(p, NULL, 16);
        lc = 0;
        uc = 0;

        p = get_field(line, 12);
        if (p && *p != ';') {
            uc = strtoul(p, NULL, 16);
        }

        p = get_field(line, 13);
        if (p && *p != ';') {
            lc = strtoul(p, NULL, 16);
        }
        ci = &tab[code];
        if (uc > 0 || lc > 0) {
            assert(code <= CHARCODE_MAX);
            if (uc > 0) {
                assert(ci->uLength == 0);
                ci->uLength = 1;
                ci->uData[0] = uc;
            }
            if (lc > 0) {
                assert(ci->l_len == 0);
                ci->l_len = 1;
                ci->lData[0] = lc;
            }
        }

        {
            int i;
            getFieldBuffer(buf1, sizeof(buf1), line, 2);
            i = findName(unicodeGcName, countof(unicodeGcName), buf1);
            if (i < 0) {
                fprintf(stderr, "General category '%s' not found\n",
                        buf1);
                exit(1);
            }
            ci->generalCategory = i;
        }

        p = get_field(line, 3);
        if (p && *p != ';' && *p != '\0') {
            int cc;
            cc = strtoul(p, NULL, 0);
            if (cc != 0) {
                assert(code <= CHARCODE_MAX);
                ci->combiningClass = cc;
                //                printf("%05x: %d\n", code, ci->combining_class);
            }
        }

        p = get_field(line, 5);
        if (p && *p != ';' && *p != '\0') {
            int size;
            assert(code <= CHARCODE_MAX);
            ci->isCompat = 0;
            if (*p == '<') {
                while (*p != '\0' && *p != '>')
                    p++;
                if (*p == '>')
                    p++;
                ci->isCompat = 1;
            }
            size = 0;
            for(;;) {
                while (isspace(*p))
                    p++;
                if (!isxdigit(*p))
                    break;
                addChar(&ci->decompData, &size, &ci->decompLength, strtoul(p, (char **)&p, 16));
            }
#if 0
            {
                int i;
                static int count, directCount;

                printf("%05x: %c", code, ci->isCompat ? 'C': ' ');
                for(i = 0; i < ci->decompLength; i++)
                    printf(" %05x", ci->decompData[i]);
                printf("\n");
                count++;
                directCount += ci->decompLength;
                //                printf("%d %d\n", count, d_count);
            }
#endif
        }

        p = get_field(line, 9);
        if (p && *p == 'Y') {
            setProperty(code, PROP_Bidi_Mirrored, 1);
        }

        /* handle ranges */
        getFieldBuffer(buf1, sizeof(buf1), line, 1);
        if (strstr(buf1, " Last>")) {
            int i;
            //            printf("range: 0x%x-%0x\n", last_code, code);
            assert(ci->decompLength == 0);
            assert(ci->scriptExtensionLength == 0);
            for(i = lastCode + 1; i < code; i++) {
                unicodeDb[i] = *ci;
            }
        }
        lastCode = code;
    }

    fclose(f);
}

void parseSpecialCasing(CCInfo *tab, const char *filename)
{
    FILE *f;
    char line[1024];
    const char *p;
    int code;
    CCInfo *ci;

    f = fopen(filename, "rb");
    if (!f) {
        perror(filename);
        exit(1);
    }

    for(;;) {
        if (!get_line(line, sizeof(line), f))
            break;
        p = line;
        while (isspace(*p))
            p++;
        if (*p == '#')
            continue;

        p = get_field(line, 0);
        if (!p)
            continue;
        code = strtoul(p, NULL, 16);
        assert(code <= CHARCODE_MAX);
        ci = &tab[code];

        p = get_field(line, 4);
        if (p) {
            /* locale dependent casing */
            while (isspace(*p))
                p++;
            if (*p != '#' && *p != '\0')
                continue;
        }


        p = get_field(line, 1);
        if (p && *p != ';') {
            ci->l_len = 0;
            for(;;) {
                while (isspace(*p))
                    p++;
                if (*p == ';')
                    break;
                assert(ci->l_len < CC_LEN_MAX);
                ci->lData[ci->l_len++] = strtoul(p, (char **)&p, 16);
            }

            if (ci->l_len == 1 && ci->lData[0] == code)
                ci->l_len = 0;
        }

        p = get_field(line, 3);
        if (p && *p != ';') {
            ci->uLength = 0;
            for(;;) {
                while (isspace(*p))
                    p++;
                if (*p == ';')
                    break;
                assert(ci->uLength < CC_LEN_MAX);
                ci->uData[ci->uLength++] = strtoul(p, (char **)&p, 16);
            }

            if (ci->uLength == 1 && ci->uData[0] == code)
                ci->uLength = 0;
        }
    }

    fclose(f);
}

void parseCaseFolding(CCInfo *tab, const char *filename)
{
    FILE *f;
    char line[1024];
    const char *p;
    int code, status;
    CCInfo *ci;

    f = fopen(filename, "rb");
    if (!f) {
        perror(filename);
        exit(1);
    }

    for(;;) {
        if (!get_line(line, sizeof(line), f))
            break;
        p = line;
        while (isspace(*p))
            p++;
        if (*p == '#')
            continue;

        p = get_field(line, 0);
        if (!p)
            continue;
        code = strtoul(p, NULL, 16);
        assert(code <= CHARCODE_MAX);
        ci = &tab[code];

        p = get_field(line, 1);
        if (!p)
            continue;
        /* locale dependent casing */
        while (isspace(*p))
            p++;
        status = *p;
        if (status != 'C' && status != 'S' && status != 'F')
            continue;

        p = get_field(line, 2);
        assert(p != NULL);
        if (status == 'S') {
            /* we always select the simple case folding and assume it
             * comes after the full case folding case */
            assert(ci->fLength >= 2);
            ci->fLength = 0;
        } else {
            assert(ci->fLength == 0);
        }
        for(;;) {
            while (isspace(*p))
                p++;
            if (*p == ';')
                break;
            assert(ci->l_len < CC_LEN_MAX);
            ci->f_data[ci->fLength++] = strtoul(p, (char **)&p, 16);
        }
    }

    fclose(f);
}

void parseCompositionExclusions(const char *filename)
{
    FILE *f;
    char line[4096], *p;
    uint32_t c0;

    f = fopen(filename, "rb");
    if (!f) {
        perror(filename);
        exit(1);
    }

    for(;;) {
        if (!get_line(line, sizeof(line), f))
            break;
        p = line;
        while (isspace(*p))
            p++;
        if (*p == '#' || *p == '@' || *p == '\0')
            continue;
        c0 = strtoul(p, (char **)&p, 16);
        assert(c0 > 0 && c0 <= CHARCODE_MAX);
        unicodeDb[c0].isExcluded = TRUE;
    }
    fclose(f);
}

void parseDerivedCoreProperties(const char *filename)
{
    FILE *f;
    char line[4096], *p, buffer[256], *q;
    uint32_t c0, c1, c;
    int i;

    f = fopen(filename, "rb");
    if (!f) {
        perror(filename);
        exit(1);
    }

    for(;;) {
        if (!get_line(line, sizeof(line), f))
            break;
        p = line;
        while (isspace(*p))
            p++;
        if (*p == '#' || *p == '@' || *p == '\0')
            continue;
        c0 = strtoul(p, (char **)&p, 16);
        if (*p == '.' && p[1] == '.') {
            p += 2;
            c1 = strtoul(p, (char **)&p, 16);
        } else {
            c1 = c0;
        }
        assert(c1 <= CHARCODE_MAX);
        p += strspn(p, " \t");
        if (*p == ';') {
            p++;
            p += strspn(p, " \t");
            q = buffer;
            while (*p != '\0' && *p != ' ' && *p != '#' && *p != '\t' && *p != ';') {
                if ((q - buffer) < sizeof(buffer) - 1)
                    *q++ = *p;
                p++;
            }
            *q = '\0';
            i = findName(unicodePropertyName,
                          countof(unicodePropertyName), buffer);
            if (i < 0) {
                if (!strcmp(buffer, "Grapheme_Link"))
                    goto next;
                fprintf(stderr, "Property not found: %s\n", buffer);
                exit(1);
            }
            for(c = c0; c <= c1; c++) {
                setProperty(c, i, 1);
            }
next: ;
        }
    }
    fclose(f);
}

void parseDerivedNormProperties(const char *filename)
{
    FILE *f;
    char line[4096], *p, buffer[256], *q;
    uint32_t c0, c1, c;

    f = fopen(filename, "rb");
    if (!f) {
        perror(filename);
        exit(1);
    }

    for(;;) {
        if (!get_line(line, sizeof(line), f))
            break;
        p = line;
        while (isspace(*p))
            p++;
        if (*p == '#' || *p == '@' || *p == '\0')
            continue;
        c0 = strtoul(p, (char **)&p, 16);
        if (*p == '.' && p[1] == '.') {
            p += 2;
            c1 = strtoul(p, (char **)&p, 16);
        } else {
            c1 = c0;
        }
        assert(c1 <= CHARCODE_MAX);
        p += strspn(p, " \t");
        if (*p == ';') {
            p++;
            p += strspn(p, " \t");
            q = buffer;
            while (*p != '\0' && *p != ' ' && *p != '#' && *p != '\t') {
                if ((q - buffer) < sizeof(buffer) - 1)
                    *q++ = *p;
                p++;
            }
            *q = '\0';
            if (!strcmp(buffer, "Changes_When_NFKC_Casefolded")) {
                for(c = c0; c <= c1; c++) {
                    setProperty(c, PROP_Changes_When_NFKC_Casefolded, 1);
                }
            }
        }
    }
    fclose(f);
}

void parsePropertyList(const char *filename)
{
    FILE *f;
    char line[4096], *p, buffer[256], *q;
    uint32_t c0, c1, c;
    int i;

    f = fopen(filename, "rb");
    if (!f) {
        perror(filename);
        exit(1);
    }

    for(;;) {
        if (!get_line(line, sizeof(line), f))
            break;
        p = line;
        while (isspace(*p))
            p++;
        if (*p == '#' || *p == '@' || *p == '\0')
            continue;
        c0 = strtoul(p, (char **)&p, 16);
        if (*p == '.' && p[1] == '.') {
            p += 2;
            c1 = strtoul(p, (char **)&p, 16);
        } else {
            c1 = c0;
        }
        assert(c1 <= CHARCODE_MAX);
        p += strspn(p, " \t");
        if (*p == ';') {
            p++;
            p += strspn(p, " \t");
            q = buffer;
            while (*p != '\0' && *p != ' ' && *p != '#' && *p != '\t') {
                if ((q - buffer) < sizeof(buffer) - 1)
                    *q++ = *p;
                p++;
            }
            *q = '\0';
            i = findName(unicodePropertyName,
                          countof(unicodePropertyName), buffer);
            if (i < 0) {
                fprintf(stderr, "Property not found: %s\n", buffer);
                exit(1);
            }
            for(c = c0; c <= c1; c++) {
                setProperty(c, i, 1);
            }
        }
    }
    fclose(f);
}

#define SEQ_MAX_LEN 16

static BOOL isEmojiModifier(uint32_t c)
{
    return (c >= 0x1f3fb && c <= 0x1f3ff);
}

static void addSequenceProperty(int index, int seqLength, int *seq)
{
    int i;
    
    assert(index < SEQUENCE_PROP_COUNT);
    switch(index) {
    case SEQUENCE_PROP_Basic_Emoji:
        /* convert to 2 properties lists */
        if (seqLength == 1) {
            setProperty(seq[0], PROP_Basic_Emoji1, 1);
        } else if (seqLength == 2 && seq[1] == 0xfe0f) {
            setProperty(seq[0], PROP_Basic_Emoji2, 1);
        } else {
            abort();
        }
        break;
    case SEQUENCE_PROP_RGI_Emoji_Modifier_Sequence:
        assert(seqLength == 2);
        assert(isEmojiModifier(seq[1]));
        assert(getProperty(seq[0], PROP_Emoji_Modifier_Base));
        setProperty(seq[0], PROP_RGI_Emoji_Modifier_Sequence, 1);
        break;
    case SEQUENCE_PROP_RGI_Emoji_Flag_Sequence:
        {
            int code;
            assert(seqLength == 2);
            assert(seq[0] >= 0x1F1E6 && seq[0] <= 0x1F1FF);
            assert(seq[1] >= 0x1F1E6 && seq[1] <= 0x1F1FF);
            code = (seq[0] - 0x1F1E6) * 26 + (seq[1] - 0x1F1E6);
            /* XXX: would be more compact with a simple bitmap -> 676 bits */
            setProperty(code, PROP_RGI_Emoji_Flag_Sequence, 1);
        }
        break;
    case SEQUENCE_PROP_RGI_Emoji_ZWJ_Sequence:
        reStringAdd(&rgiEmojiZwjSequence, seqLength, (uint32_t *)seq);
        break;
    case SEQUENCE_PROP_RGI_Emoji_Tag_Sequence:
        {
            assert(seqLength >= 3);
            assert(seq[0] == 0x1F3F4);
            assert(seq[seqLength - 1] == 0xE007F);
            for(i = 1; i < seqLength - 1; i++) {
                assert(seq[i] >= 0xe0001 && seq[i] <= 0xe007e);
                dynamicBufferPutc(&rgiEmojiTagSequence, seq[i] - 0xe0000);
            }
            dynamicBufferPutc(&rgiEmojiTagSequence, 0);
        }
        break;
    case SEQUENCE_PROP_Emoji_Keycap_Sequence:
        assert(seqLength == 3);
        assert(seq[1] == 0xfe0f);
        assert(seq[2] == 0x20e3);
        setProperty(seq[0], PROP_Emoji_Keycap_Sequence, 1);
        break;
    default:
        assert(0);
    }
}

void parseSequencePropertyList(const char *filename)
{
    FILE *f;
    char line[4096], *p, buffer[256], *q, *pStart;
    uint32_t c0, c1, c;
    int index, seqLength;
    int seq[SEQ_MAX_LEN];
    
    f = fopen(filename, "rb");
    if (!f) {
        perror(filename);
        exit(1);
    }

    for(;;) {
        if (!get_line(line, sizeof(line), f))
            break;
        p = line;
        while (isspace(*p))
            p++;
        if (*p == '#' || *p == '@' || *p == '\0')
            continue;
        pStart = p;

        /* find the sequence property name */
        p = strchr(p, ';');
        if (!p)
            continue;
        p++;
        p += strspn(p, " \t");
        q = buffer;
        while (*p != '\0' && *p != ' ' && *p != '#' && *p != '\t' && *p != ';') {
            if ((q - buffer) < sizeof(buffer) - 1)
                *q++ = *p;
            p++;
        }
        *q = '\0';
        index = findName(unicodeSequencePropertyName,
                      countof(unicodeSequencePropertyName), buffer);
        if (index < 0) {
            fprintf(stderr, "Property not found: %s\n", buffer);
            exit(1);
        }
        
        p = pStart;
        c0 = strtoul(p, (char **)&p, 16);
        assert(c0 <= CHARCODE_MAX);
        
        if (*p == '.' && p[1] == '.') {
            p += 2;
            c1 = strtoul(p, (char **)&p, 16);
            assert(c1 <= CHARCODE_MAX);
            for(c = c0; c <= c1; c++) {
                seq[0] = c;
                addSequenceProperty(index, 1, seq);
            }
        } else {
            seqLength = 0;
            seq[seqLength++] = c0;
            for(;;) {
                while (isspace(*p))
                    p++;
                if (*p == ';' || *p == '\0')
                    break;
                c0 = strtoul(p, (char **)&p, 16);
                assert(c0 <= CHARCODE_MAX);
                assert(seqLength < countof(seq));
                seq[seqLength++] = c0;
            }
            addSequenceProperty(index, seqLength, seq);
        }
    }
    fclose(f);
}

void parseScripts(const char *filename)
{
    FILE *f;
    char line[4096], *p, buffer[256], *q;
    uint32_t c0, c1, c;
    int i;

    f = fopen(filename, "rb");
    if (!f) {
        perror(filename);
        exit(1);
    }

    for(;;) {
        if (!get_line(line, sizeof(line), f))
            break;
        p = line;
        while (isspace(*p))
            p++;
        if (*p == '#' || *p == '@' || *p == '\0')
            continue;
        c0 = strtoul(p, (char **)&p, 16);
        if (*p == '.' && p[1] == '.') {
            p += 2;
            c1 = strtoul(p, (char **)&p, 16);
        } else {
            c1 = c0;
        }
        assert(c1 <= CHARCODE_MAX);
        p += strspn(p, " \t");
        if (*p == ';') {
            p++;
            p += strspn(p, " \t");
            q = buffer;
            while (*p != '\0' && *p != ' ' && *p != '#' && *p != '\t') {
                if ((q - buffer) < sizeof(buffer) - 1)
                    *q++ = *p;
                p++;
            }
            *q = '\0';
            i = findName(unicodeScriptName,
                          countof(unicodeScriptName), buffer);
            if (i < 0) {
                fprintf(stderr, "Unknown script: '%s'\n", buffer);
                exit(1);
            }
            for(c = c0; c <= c1; c++)
                unicodeDb[c].script = i;
        }
    }
    fclose(f);
}

void parseScriptExtensions(const char *filename)
{
    FILE *f;
    char line[4096], *p, buffer[256], *q;
    uint32_t c0, c1, c;
    int i;
    uint8_t scriptExtension[255];
    int scriptExtensionLength;

    f = fopen(filename, "rb");
    if (!f) {
        perror(filename);
        exit(1);
    }

    for(;;) {
        if (!get_line(line, sizeof(line), f))
            break;
        p = line;
        while (isspace(*p))
            p++;
        if (*p == '#' || *p == '@' || *p == '\0')
            continue;
        c0 = strtoul(p, (char **)&p, 16);
        if (*p == '.' && p[1] == '.') {
            p += 2;
            c1 = strtoul(p, (char **)&p, 16);
        } else {
            c1 = c0;
        }
        assert(c1 <= CHARCODE_MAX);
        p += strspn(p, " \t");
        scriptExtensionLength = 0;
        if (*p == ';') {
            p++;
            for(;;) {
                p += strspn(p, " \t");
                q = buffer;
                while (*p != '\0' && *p != ' ' && *p != '#' && *p != '\t') {
                    if ((q - buffer) < sizeof(buffer) - 1)
                        *q++ = *p;
                    p++;
                }
                *q = '\0';
                if (buffer[0] == '\0')
                    break;
                i = findName(unicodeScriptShortName,
                              countof(unicodeScriptShortName), buffer);
                if (i < 0) {
                    fprintf(stderr, "Script not found: %s\n", buffer);
                    exit(1);
                }
                assert(scriptExtensionLength < sizeof(scriptExtension));
                scriptExtension[scriptExtensionLength++] = i;
            }
            for(c = c0; c <= c1; c++) {
                CCInfo *ci = &unicodeDb[c];
                ci->scriptExtensionLength = scriptExtensionLength;
                ci->scriptExtension = malloc(sizeof(ci->scriptExtension[0]) * scriptExtensionLength);
                for(i = 0; i < scriptExtensionLength; i++)
                    ci->scriptExtension[i] = scriptExtension[i];
            }
        }
    }
    fclose(f);
}

void dumpCcInfo(CCInfo *ci, int i)
{
    int j;
    printf("%05x:", i);
    if (ci->uLength != 0) {
        printf(" U:");
        for(j = 0; j < ci->uLength; j++)
            printf(" %05x", ci->uData[j]);
    }
    if (ci->l_len != 0) {
        printf(" L:");
        for(j = 0; j < ci->l_len; j++)
            printf(" %05x", ci->lData[j]);
    }
    if (ci->fLength != 0) {
        printf(" F:");
        for(j = 0; j < ci->fLength; j++)
            printf(" %05x", ci->f_data[j]);
    }
    printf("\n");
}

void dumpUnicodeData(CCInfo *tab)
{
    int i;
    CCInfo *ci;
    for(i = 0; i <= CHARCODE_MAX; i++) {
        ci = &tab[i];
        if (ci->uLength != 0 || ci->l_len != 0 || ci->fLength != 0) {
            dumpCcInfo(ci, i);
        }
    }
}

BOOL isComplicatedCase(const CCInfo *ci)
{
    return (ci->uLength > 1 || ci->l_len > 1 ||
            (ci->uLength > 0 && ci->l_len > 0) ||
            (ci->fLength != ci->l_len) ||
            (memcmp(ci->f_data, ci->lData, ci->fLength * sizeof(ci->f_data[0])) != 0));
}

#ifndef USE_TEST
enum {
    RUN_TYPE_U,
    RUN_TYPE_L,
    RUN_TYPE_UF,
    RUN_TYPE_LF,
    RUN_TYPE_UL,
    RUN_TYPE_LSU,
    RUN_TYPE_U2L_399_EXT2,
    RUN_TYPE_UF_D20,
    RUN_TYPE_UF_D1_EXT,
    RUN_TYPE_U_EXT,
    RUN_TYPE_LF_EXT,
    RUN_TYPE_UF_EXT2,
    RUN_TYPE_LF_EXT2,
    RUN_TYPE_UF_EXT3,
};
#endif

const char *runTypeString[] = {
    "U",
    "L",
    "UF",
    "LF",
    "UL",
    "LSU",
    "U2L_399_EXT2",
    "UF_D20",
    "UF_D1_EXT",
    "U_EXT",
    "LF_EXT",
    "UF_EXT2",
    "LF_EXT2",
    "UF_EXT3",
};

typedef struct {
    int code;
    int length;
    int type;
    int data;
    int ext_len;
    int extensionData[3];
    int dataIndex; /* 'data' coming from the table */
} TableEntry;

static int simpleToLower(CCInfo *tab, int c)
{
    if (tab[c].l_len != 1)
        return c;
    return tab[c].lData[0];
}

/* code (17), len (7), type (4) */

void findRunType(TableEntry *te, CCInfo *tab, int code)
{
    int isLower, length;
    CCInfo *ci, *ci1, *ci2;

    ci = &tab[code];
    ci1 = &tab[code + 1];
    ci2 = &tab[code + 2];
    te->code = code;

    if (ci->l_len == 1 && ci->lData[0] == code + 2 &&
        ci->fLength == 1 && ci->f_data[0] == ci->lData[0] &&
        ci->uLength == 0 &&

        ci1->l_len == 1 && ci1->lData[0] == code + 2 &&
        ci1->fLength == 1 && ci1->f_data[0] == ci1->lData[0] &&
        ci1->uLength == 1 && ci1->uData[0] == code &&

        ci2->l_len == 0 &&
        ci2->fLength == 0 &&
        ci2->uLength == 1 && ci2->uData[0] == code) {
        te->length = 3;
        te->data = 0;
        te->type = RUN_TYPE_LSU;
        return;
    }

    if (isComplicatedCase(ci)) {
        length = 1;
        while (code + length <= CHARCODE_MAX) {
            ci1 = &tab[code + length];
            if (ci1->uLength != 1 ||
                ci1->uData[0] != ci->uData[0] + length ||
                ci1->l_len != 0 ||
                ci1->fLength != 1 || ci1->f_data[0] != ci1->uData[0])
                break;
            length++;
        }
        if (length > 1) {
            te->length = length;
            te->type = RUN_TYPE_UF;
            te->data = ci->uData[0];
            return;
        }

        if (ci->l_len == 0 &&
            ci->uLength == 2 && ci->uData[1] == 0x399 &&
            ci->fLength == 2 && ci->f_data[1] == 0x3B9 &&
            ci->f_data[0] == simpleToLower(tab, ci->uData[0])) {
            length = 1;
            while (code + length <= CHARCODE_MAX) {
                ci1 = &tab[code + length];
                if (!(ci1->uLength == 2 &&
                      ci1->uData[1] == ci->uData[1] &&
                      ci1->uData[0] == ci->uData[0] + length &&
                      ci1->fLength == 2 &&
                      ci1->f_data[1] == ci->f_data[1] &&
                      ci1->f_data[0] == ci->f_data[0] + length &&
                      ci1->l_len == 0))
                    break;
                length++;
            }
            te->length = length;
            te->type = RUN_TYPE_UF_EXT2;
            te->extensionData[0] = ci->uData[0];
            te->extensionData[1] = ci->uData[1];
            te->ext_len = 2;
            return;
        }

        if (ci->uLength == 2 && ci->uData[1] == 0x399 &&
            ci->l_len == 1 &&
            ci->fLength == 1 && ci->f_data[0] == ci->lData[0]) {
            length = 1;
            while (code + length <= CHARCODE_MAX) {
                ci1 = &tab[code + length];
                if (!(ci1->uLength == 2 &&
                      ci1->uData[1] == 0x399 &&
                      ci1->uData[0] == ci->uData[0] + length &&
                      ci1->l_len == 1 &&
                      ci1->lData[0] == ci->lData[0] + length &&
                      ci1->fLength == 1 && ci1->f_data[0] == ci1->lData[0]))
                    break;
                length++;
            }
            te->length = length;
            te->type = RUN_TYPE_U2L_399_EXT2;
            te->extensionData[0] = ci->uData[0];
            te->extensionData[1] = ci->lData[0];
            te->ext_len = 2;
            return;
        }

        if (ci->l_len == 1 && ci->uLength == 0 && ci->fLength == 0) {
            length = 1;
            while (code + length <= CHARCODE_MAX) {
                ci1 = &tab[code + length];
                if (!(ci1->l_len == 1 &&
                      ci1->lData[0] == ci->lData[0] + length &&
                      ci1->uLength == 0 && ci1->fLength == 0))
                    break;
                length++;
            }
            te->length = length;
            te->type = RUN_TYPE_L;
            te->data = ci->lData[0];
            return;
        }

        if (ci->l_len == 0 &&
            ci->uLength == 1 &&
            ci->uData[0] < 0x1000 &&
            ci->fLength == 1 && ci->f_data[0] == ci->uData[0] + 0x20) {
            te->length = 1;
            te->type = RUN_TYPE_UF_D20;
            te->data = ci->uData[0];
        } else if (ci->l_len == 0 &&
                   ci->uLength == 1 &&
                   ci->fLength == 1 && ci->f_data[0] == ci->uData[0] + 1) {
            te->length = 1;
            te->type = RUN_TYPE_UF_D1_EXT;
            te->extensionData[0] = ci->uData[0];
            te->ext_len = 1;
        } else if (ci->l_len == 2 && ci->uLength == 0 && ci->fLength == 2 &&
                   ci->lData[0] == ci->f_data[0] &&
                   ci->lData[1] == ci->f_data[1]) {
            te->length = 1;
            te->type = RUN_TYPE_LF_EXT2;
            te->extensionData[0] = ci->lData[0];
            te->extensionData[1] = ci->lData[1];
            te->ext_len = 2;
        } else if (ci->uLength == 2 && ci->l_len == 0 && ci->fLength == 2 &&
                   ci->f_data[0] == simpleToLower(tab, ci->uData[0]) &&
                   ci->f_data[1] == simpleToLower(tab, ci->uData[1])) {
            te->length = 1;
            te->type = RUN_TYPE_UF_EXT2;
            te->extensionData[0] = ci->uData[0];
            te->extensionData[1] = ci->uData[1];
            te->ext_len = 2;
        } else if (ci->uLength == 3 && ci->l_len == 0 && ci->fLength == 3 &&
                   ci->f_data[0] == simpleToLower(tab, ci->uData[0]) &&
                   ci->f_data[1] == simpleToLower(tab, ci->uData[1]) &&
                   ci->f_data[2] == simpleToLower(tab, ci->uData[2])) {
            te->length = 1;
            te->type = RUN_TYPE_UF_EXT3;
            te->extensionData[0] = ci->uData[0];
            te->extensionData[1] = ci->uData[1];
            te->extensionData[2] = ci->uData[2];
            te->ext_len = 3;
        } else if (ci->uLength == 2 && ci->l_len == 0 && ci->fLength == 1) {
            // U+FB05 LATIN SMALL LIGATURE LONG S T
            assert(code == 0xFB05);
            te->length = 1;
            te->type = RUN_TYPE_UF_EXT2;
            te->extensionData[0] = ci->uData[0];
            te->extensionData[1] = ci->uData[1];
            te->ext_len = 2;
        } else if (ci->uLength == 3 && ci->l_len == 0 && ci->fLength == 1) {
            // U+1FD3 GREEK SMALL LETTER IOTA WITH DIALYTIKA AND OXIA or
            // U+1FE3 GREEK SMALL LETTER UPSILON WITH DIALYTIKA AND OXIA
            assert(code == 0x1FD3 || code == 0x1FE3);
            te->length = 1;
            te->type = RUN_TYPE_UF_EXT3;
            te->extensionData[0] = ci->uData[0];
            te->extensionData[1] = ci->uData[1];
            te->extensionData[2] = ci->uData[2];
            te->ext_len = 3;
        } else {
            printf("unsupported encoding case:\n");
            dumpCcInfo(ci, code);
            abort();
        }
    } else {
        /* look for a run of identical conversions */
        length = 0;
        for(;;) {
            if (code >= CHARCODE_MAX || length >= 126)
                break;
            ci = &tab[code + length];
            ci1 = &tab[code + length + 1];
            if (isComplicatedCase(ci) || isComplicatedCase(ci1)) {
                break;
            }
            if (ci->l_len != 1 || ci->lData[0] != code + length + 1)
                break;
            if (ci1->uLength != 1 || ci1->uData[0] != code + length)
                break;
            length += 2;
        }
        if (length > 0) {
            te->length = length;
            te->type = RUN_TYPE_UL;
            te->data = 0;
            return;
        }

        ci = &tab[code];
        isLower = ci->l_len > 0;
        length = 1;
        while (code + length <= CHARCODE_MAX) {
            ci1 = &tab[code + length];
            if (isComplicatedCase(ci1))
                break;
            if (isLower) {
                if (ci1->l_len != 1 ||
                    ci1->lData[0] != ci->lData[0] + length)
                    break;
            } else {
                if (ci1->uLength != 1 ||
                    ci1->uData[0] != ci->uData[0] + length)
                    break;
            }
            length++;
        }
        te->length = length;
        if (isLower) {
            te->type = RUN_TYPE_LF;
            te->data = ci->lData[0];
        } else {
            te->type = RUN_TYPE_U;
            te->data = ci->uData[0];
        }
    }
}

TableEntry convTable[1000];
int convTableLength;
int extensionData[1000];
int extensionDataLength;

void dumpCaseConvTable1(void)
{
    int i, j;
    const TableEntry *te;

    for(i = 0; i < convTableLength; i++) {
        te = &convTable[i];
        printf("%05x %02x %-10s %05x",
               te->code, te->length, runTypeString[te->type], te->data);
        for(j = 0; j < te->ext_len; j++) {
            printf(" %05x", te->extensionData[j]);
        }
        printf("\n");
    }
    printf("table_len=%d ext_len=%d\n", convTableLength, extensionDataLength);
}

int findDataIndex(const TableEntry *convTable, int length, int data)
{
    int i;
    const TableEntry *te;
    for(i = 0; i < length; i++) {
        te = &convTable[i];
        if (te->code == data)
            return i;
    }
    return -1;
}

int findExtensionDataIndex(int data)
{
    int i;
    for(i = 0; i < extensionDataLength; i++) {
        if (extensionData[i] == data)
            return i;
    }
    assert(extensionDataLength < countof(extensionData));
    extensionData[extensionDataLength++] = data;
    return extensionDataLength - 1;
}

void buildConvTable(CCInfo *tab)
{
    int code, i, j;
    CCInfo *ci;
    TableEntry *te;

    te = convTable;
    for(code = 0; code <= CHARCODE_MAX; code++) {
        ci = &tab[code];
        if (ci->uLength == 0 && ci->l_len == 0 && ci->fLength == 0)
            continue;
        assert(te - convTable < countof(convTable));
        findRunType(te, tab, code);
#if 0
        if (te->type == RUN_TYPE_TODO) {
            printf("TODO: ");
            dumpCcInfo(ci, code);
        }
#endif
        assert(te->length <= 127);
        code += te->length - 1;
        te++;
    }
    convTableLength = te - convTable;

    /* find the data index */
    for(i = 0; i < convTableLength; i++) {
        int dataIndex;
        te = &convTable[i];

        switch(te->type) {
        case RUN_TYPE_U:
        case RUN_TYPE_L:
        case RUN_TYPE_UF:
        case RUN_TYPE_LF:
            dataIndex = findDataIndex(convTable, convTableLength, te->data);
            if (dataIndex < 0) {
                switch(te->type) {
                case RUN_TYPE_U:
                    te->type = RUN_TYPE_U_EXT;
                    te->ext_len = 1;
                    te->extensionData[0] = te->data;
                    break;
                case RUN_TYPE_LF:
                    te->type = RUN_TYPE_LF_EXT;
                    te->ext_len = 1;
                    te->extensionData[0] = te->data;
                    break;
                default:
                    printf("%05x: index not found\n", te->code);
                    exit(1);
                }
            } else {
                te->dataIndex = dataIndex;
            }
            break;
        case RUN_TYPE_UF_D20:
            te->dataIndex = te->data;
            break;
        }
    }

    /* find the data index for ext_data */
    for(i = 0; i < convTableLength; i++) {
        te = &convTable[i];
        if (te->type == RUN_TYPE_UF_EXT3) {
            int p, v;
            v = 0;
            for(j = 0; j < 3; j++) {
                p = findExtensionDataIndex(te->extensionData[j]);
                assert(p < 16);
                v = (v << 4) | p;
            }
            te->dataIndex = v;
        }
    }

    for(i = 0; i < convTableLength; i++) {
        te = &convTable[i];
        if (te->type == RUN_TYPE_LF_EXT2 ||
            te->type == RUN_TYPE_UF_EXT2 ||
            te->type == RUN_TYPE_U2L_399_EXT2) {
            int p, v;
            v = 0;
            for(j = 0; j < 2; j++) {
                p = findExtensionDataIndex(te->extensionData[j]);
                assert(p < 64);
                v = (v << 6) | p;
            }
            te->dataIndex = v;
        }
    }

    for(i = 0; i < convTableLength; i++) {
        te = &convTable[i];
        if (te->type == RUN_TYPE_UF_D1_EXT ||
            te->type == RUN_TYPE_U_EXT ||
            te->type == RUN_TYPE_LF_EXT) {
            te->dataIndex = findExtensionDataIndex(te->extensionData[0]);
        }
    }
#ifdef DUMP_CASE_CONV_TABLE
    dumpCaseConvTable1();
#endif
}

void dumpCaseConvTable(FILE *f)
{
    int i;
    uint32_t v;
    const TableEntry *te;

    totalTables++;
    totalTableBytes += convTableLength * sizeof(uint32_t);
    fprintf(f, "static const uint32_t case_conv_table1[%d] = {", convTableLength);
    for(i = 0; i < convTableLength; i++) {
        if (i % 4 == 0)
            fprintf(f, "\n   ");
        te = &convTable[i];
        v = te->code << (32 - 17);
        v |= te->length << (32 - 17 - 7);
        v |= te->type << (32 - 17 - 7 - 4);
        v |= te->dataIndex >> 8;
        fprintf(f, " 0x%08x,", v);
    }
    fprintf(f, "\n};\n\n");

    totalTables++;
    totalTableBytes += convTableLength;
    fprintf(f, "static const uint8_t case_conv_table2[%d] = {", convTableLength);
    for(i = 0; i < convTableLength; i++) {
        if (i % 8 == 0)
            fprintf(f, "\n   ");
        te = &convTable[i];
        fprintf(f, " 0x%02x,", te->dataIndex & 0xff);
    }
    fprintf(f, "\n};\n\n");

    totalTables++;
    totalTableBytes += extensionDataLength * sizeof(uint16_t);
    fprintf(f, "static const uint16_t case_conv_ext[%d] = {", extensionDataLength);
    for(i = 0; i < extensionDataLength; i++) {
        if (i % 8 == 0)
            fprintf(f, "\n   ");
        fprintf(f, " 0x%04x,", extensionData[i]);
    }
    fprintf(f, "\n};\n\n");
}


static CCInfo *globalTable;

static int stackPointerCcCompare(const void *p1, const void *p2)
{
    CCInfo *c1 = &globalTable[*(const int *)p1];
    CCInfo *c2 = &globalTable[*(const int *)p2];
    if (c1->fLength < c2->fLength) {
        return -1;
    } else if (c2->fLength < c1->fLength) {
        return 1;
    } else {
        return memcmp(c1->f_data, c2->f_data, sizeof(c1->f_data[0]) * c1->fLength);
    }
}

/* dump the case special cases (multi character results which are
   identical and need specific handling in lre_canonicalize() */
void dumpCaseFoldingSpecialCases(CCInfo *tab)
{
    int i, length, j;
    int *perm;

    perm = malloc(sizeof(perm[0]) * (CHARCODE_MAX + 1));
    for(i = 0; i <= CHARCODE_MAX; i++)
        perm[i] = i;
    globalTable = tab;
    qsort(perm, CHARCODE_MAX + 1, sizeof(perm[0]), stackPointerCcCompare);
    for(i = 0; i <= CHARCODE_MAX;) {
        if (tab[perm[i]].fLength <= 1) {
            i++;
        } else {
            length = 1;
            while ((i + length) <= CHARCODE_MAX && !stackPointerCcCompare(&perm[i], &perm[i + length]))
                length++;

            if (length > 1) {
                for(j = i; j < i + length; j++)
                    dumpCcInfo(&tab[perm[j]], perm[j]);
            }
            i += length;
        }
    }
    free(perm);
    globalTable = NULL;
}


int tabcmp(const int *tab1, const int *tab2, int n)
{
    int i;
    for(i = 0; i < n; i++) {
        if (tab1[i] != tab2[i])
            return -1;
    }
    return 0;
}

void dumpString(const char *str, const int *buffer, int length)
{
    int i;
    printf("%s=", str);
    for(i = 0; i < length; i++)
        printf(" %05x", buffer[i]);
    printf("\n");
}

void computeInternalProperties(void)
{
    int i;
    BOOL hasUl;

    for(i = 0; i <= CHARCODE_MAX; i++) {
        CCInfo *ci = &unicodeDb[i];
        hasUl = (ci->uLength != 0 || ci->l_len != 0 || ci->fLength != 0);
        if (hasUl) {
            assert(getProperty(i, PROP_Cased));
        } else {
            setProperty(i, PROP_Cased1, getProperty(i, PROP_Cased));
        }
        setProperty(i, PROP_ID_Continue1,
                 getProperty(i, PROP_ID_Continue) & (getProperty(i, PROP_ID_Start) ^ 1));
        setProperty(i, PROP_XID_Start1,
                 getProperty(i, PROP_ID_Start) ^ getProperty(i, PROP_XID_Start));
        setProperty(i, PROP_XID_Continue1,
                 getProperty(i, PROP_ID_Continue) ^ getProperty(i, PROP_XID_Continue));
        setProperty(i, PROP_Changes_When_Titlecased1,
                 getProperty(i, PROP_Changes_When_Titlecased) ^ (ci->uLength != 0));
        setProperty(i, PROP_Changes_When_Casefolded1,
                 getProperty(i, PROP_Changes_When_Casefolded) ^ (ci->fLength != 0));
        /* XXX: reduce table size (438 bytes) */
        setProperty(i, PROP_Changes_When_NFKC_Casefolded1,
                 getProperty(i, PROP_Changes_When_NFKC_Casefolded) ^ (ci->fLength != 0));
#if 0
        /* TEST */
#define M(x) (1U << GCAT_ ## x)
        {
            int b;
            b = ((M(Mn) | M(Cf) | M(Lm) | M(Sk)) >>
                 unicodeDb[i].generalCategory) & 1;
            setProperty(i, PROP_Cased1,
                     getProperty(i, PROP_Case_Ignorable) ^ b);
        }
#undef M
#endif
    }
}

void dumpByteTable(FILE *f, const char *cname, const uint8_t *tab, int length)
{
    int i;

    totalTables++;
    totalTableBytes += length;
    fprintf(f, "static const uint8_t %s[%d] = {", cname, length);
    for(i = 0; i < length; i++) {
        if (i % 8 == 0)
            fprintf(f, "\n   ");
        fprintf(f, " 0x%02x,", tab[i]);
    }
    fprintf(f, "\n};\n\n");
}

void dumpIndexTable(FILE *f, const char *cname, const uint8_t *tab, int length)
{
    int i, code, offset;

    totalIndex++;
    totalIndexBytes += length;
    fprintf(f, "static const uint8_t %s[%d] = {\n", cname, length);
    for(i = 0; i < length; i += 3) {
        code = tab[i] + (tab[i+1] << 8) + ((tab[i+2] & 0x1f) << 16);
        offset = ((i / 3) + 1) * 32 + (tab[i+2] >> 5);
        fprintf(f, "    0x%02x, 0x%02x, 0x%02x,", tab[i], tab[i+1], tab[i+2]);
        fprintf(f, "  // %6.5X at %d%s\n", code, offset,
                i == length - 3 ? " (upper bound)" : "");
    }
    fprintf(f, "};\n\n");
}

#define PROP_BLOCK_LEN 32

void buildPropertyTable(FILE *f, const char *name, int propertyIndex, BOOL addIndex)
{
    int i, j, n, v, offset, code;
    DynBuf dynamicBufferS, *dynamicBuffer = &dynamicBufferS;
    DynBuf dbuf1S, *dbuf1 = &dbuf1S;
    DynBuf dbuf2S, *dbuf2 = &dbuf2S;
    const uint32_t *buffer;
    int bufferLength, blockEndPosition, bit;
    char cname[128];

    dynamicBufferInitialize(dbuf1);

    for(i = 0; i <= CHARCODE_MAX;) {
        v = getProperty(i, propertyIndex);
        j = i + 1;
        while (j <= CHARCODE_MAX && getProperty(j, propertyIndex) == v) {
            j++;
        }
        n = j - i;
        if (j == (CHARCODE_MAX + 1) && v == 0)
            break; /* no need to encode last zero run */
        //printf("%05x: %d %d\n", i, n, v);
        dynamicBufferPutU32(dbuf1, n - 1);
        i += n;
    }

    dynamicBufferInitialize(dynamicBuffer);
    dynamicBufferInitialize(dbuf2);
    buffer = (uint32_t *)dbuf1->buffer;
    bufferLength = dbuf1->size / sizeof(buffer[0]);

    /* the first value is assumed to be 0 */
    assert(getProperty(0, propertyIndex) == 0);

    blockEndPosition = PROP_BLOCK_LEN;
    i = 0;
    code = 0;
    bit = 0;
    while (i < bufferLength) {
        if (addIndex && dynamicBuffer->size >= blockEndPosition && bit == 0) {
            offset = (dynamicBuffer->size - blockEndPosition);
            /* XXX: offset could be larger in case of runs of small
               lengths. Could add code to change the encoding to
               prevent it at the expense of one byte loss */
            assert(offset <= 7);
            v = code | (offset << 21);
            dynamicBufferPutc(dbuf2, v);
            dynamicBufferPutc(dbuf2, v >> 8);
            dynamicBufferPutc(dbuf2, v >> 16);
            blockEndPosition += PROP_BLOCK_LEN;
        }

        /* Compressed byte encoding:
           00..3F: 2 packed lengths: 3-bit + 3-bit
           40..5F: 5-bits plus extra byte for length
           60..7F: 5-bits plus 2 extra bytes for length
           80..FF: 7-bit length
           lengths must be incremented to get character count
           Ranges alternate between false and true return value.
         */
        v = buffer[i];
        code += v + 1;
        bit ^= 1;
        if (v < 8 && (i + 1) < bufferLength && buffer[i + 1] < 8) {
            code += buffer[i + 1] + 1;
            bit ^= 1;
            dynamicBufferPutc(dynamicBuffer, (v << 3) | buffer[i + 1]);
            i += 2;
        } else if (v < 128) {
            dynamicBufferPutc(dynamicBuffer, 0x80 + v);
            i++;
        } else if (v < (1 << 13)) {
            dynamicBufferPutc(dynamicBuffer, 0x40 + (v >> 8));
            dynamicBufferPutc(dynamicBuffer, v);
            i++;
        } else {
            assert(v < (1 << 21));
            dynamicBufferPutc(dynamicBuffer, 0x60 + (v >> 16));
            dynamicBufferPutc(dynamicBuffer, v >> 8);
            dynamicBufferPutc(dynamicBuffer, v);
            i++;
        }
    }

    if (addIndex) {
        /* last index entry */
        v = code;
        dynamicBufferPutc(dbuf2, v);
        dynamicBufferPutc(dbuf2, v >> 8);
        dynamicBufferPutc(dbuf2, v >> 16);
    }

#ifdef DUMP_TABLE_SIZE
    printf("prop %s: length=%d bytes\n", unicodePropertyName[propertyIndex],
           (int)(dynamicBuffer->size + dbuf2->size));
#endif
    snprintf(cname, sizeof(cname), "unicode_prop_%s_table", unicodePropertyName[propertyIndex]);
    dumpByteTable(f, cname, dynamicBuffer->buffer, dynamicBuffer->size);
    if (addIndex) {
        snprintf(cname, sizeof(cname), "unicode_prop_%s_index", unicodePropertyName[propertyIndex]);
        dumpIndexTable(f, cname, dbuf2->buffer, dbuf2->size);
    }

    dynamicBufferFree(dynamicBuffer);
    dynamicBufferFree(dbuf1);
    dynamicBufferFree(dbuf2);
}

void buildFlagsTables(FILE *f)
{
    buildPropertyTable(f, "Cased1", PROP_Cased1, TRUE);
    buildPropertyTable(f, "Case_Ignorable", PROP_Case_Ignorable, TRUE);
    buildPropertyTable(f, "ID_Start", PROP_ID_Start, TRUE);
    buildPropertyTable(f, "ID_Continue1", PROP_ID_Continue1, TRUE);
    buildPropertyTable(f, "Soft_Dotted", PROP_Soft_Dotted, TRUE);
}

void dumpNameTable(FILE *f, const char *cname, const char **tableName, int length,
                     const char **tableShortName)
{
    int i, w, maxw;

    maxw = 0;
    for(i = 0; i < length; i++) {
        w = strlen(tableName[i]);
        if (tableShortName && tableShortName[i][0] != '\0') {
            w += 1 + strlen(tableShortName[i]);
        }
        if (maxw < w)
            maxw = w;
    }

    /* generate a sequence of strings terminated by an empty string */
    fprintf(f, "static const char %s[] =\n", cname);
    for(i = 0; i < length; i++) {
        fprintf(f, "    \"");
        w = fprintf(f, "%s", tableName[i]);
        if (tableShortName && tableShortName[i][0] != '\0') {
            w += fprintf(f, ",%s", tableShortName[i]);
        }
        fprintf(f, "\"%*s\"\\0\"\n", 1 + maxw - w, "");
    }
    fprintf(f, ";\n\n");
}

void buildGeneralCategoryTable(FILE *f)
{
    int i, v, j, n, n1;
    DynBuf dynamicBufferS, *dynamicBuffer = &dynamicBufferS;
#ifdef DUMP_TABLE_SIZE
    int cwCount, cwLengthCount[4], cwStart;
#endif

    fprintf(f, "typedef enum {\n");
    for(i = 0; i < GCAT_COUNT; i++)
        fprintf(f, "    UNICODE_GC_%s,\n", unicodeGcName[i]);
    fprintf(f, "    UNICODE_GC_COUNT,\n");
    fprintf(f, "} UnicodeGCEnum;\n\n");

    dumpNameTable(f, "unicode_gc_name_table",
                    unicodeGcName, GCAT_COUNT,
                    unicodeGcShortName);


    dynamicBufferInitialize(dynamicBuffer);
#ifdef DUMP_TABLE_SIZE
    cwCount = 0;
    for(i = 0; i < 4; i++)
        cwLengthCount[i] = 0;
#endif
    for(i = 0; i <= CHARCODE_MAX;) {
        v = unicodeDb[i].generalCategory;
        j = i + 1;
        while (j <= CHARCODE_MAX && unicodeDb[j].generalCategory == v)
            j++;
        n = j - i;
        /* compress Lu/Ll runs */
        if (v == GCAT_Lu) {
            n1 = 1;
            while ((i + n1) <= CHARCODE_MAX && unicodeDb[i + n1].generalCategory == (v + (n1 & 1))) {
                n1++;
            }
            if (n1 > n) {
                v = 31;
                n = n1;
            }
        }
        //        printf("%05x %05x %d\n", i, n, v);
        n--;
#ifdef DUMP_TABLE_SIZE
        cwCount++;
        cwStart = dynamicBuffer->size;
#endif
        if (n < 7) {
            dynamicBufferPutc(dynamicBuffer, (n << 5) | v);
        } else if (n < 7 + 128) {
            n1 = n - 7;
            assert(n1 < 128);
            dynamicBufferPutc(dynamicBuffer, (0xf << 5) | v);
            dynamicBufferPutc(dynamicBuffer, n1);
        } else if (n < 7 + 128 + (1 << 14)) {
            n1 = n - (7 + 128);
            assert(n1 < (1 << 14));
            dynamicBufferPutc(dynamicBuffer, (0xf << 5) | v);
            dynamicBufferPutc(dynamicBuffer, (n1 >> 8) + 128);
            dynamicBufferPutc(dynamicBuffer, n1);
        } else {
            n1 = n - (7 + 128 + (1 << 14));
            assert(n1 < (1 << 22));
            dynamicBufferPutc(dynamicBuffer, (0xf << 5) | v);
            dynamicBufferPutc(dynamicBuffer, (n1 >> 16) + 128 + 64);
            dynamicBufferPutc(dynamicBuffer, n1 >> 8);
            dynamicBufferPutc(dynamicBuffer, n1);
        }
#ifdef DUMP_TABLE_SIZE
        cwLengthCount[dynamicBuffer->size - cwStart - 1]++;
#endif
        i += n + 1;
    }
#ifdef DUMP_TABLE_SIZE
    printf("general category: %d entries [", cwCount);
    for(i = 0; i < 4; i++)
        printf(" %d", cwLengthCount[i]);
    printf(" ], length=%d bytes\n", (int)dynamicBuffer->size);
#endif

    dumpByteTable(f, "unicode_gc_table", dynamicBuffer->buffer, dynamicBuffer->size);

    dynamicBufferFree(dynamicBuffer);
}

void buildScriptTable(FILE *f)
{
    int i, v, j, n, n1, type;
    DynBuf dynamicBufferS, *dynamicBuffer = &dynamicBufferS;
#ifdef DUMP_TABLE_SIZE
    int cwCount, cwLengthCount[4], cwStart;
#endif

    fprintf(f, "typedef enum {\n");
    for(i = 0; i < SCRIPT_COUNT; i++)
        fprintf(f, "    UNICODE_SCRIPT_%s,\n", unicodeScriptName[i]);
    fprintf(f, "    UNICODE_SCRIPT_COUNT,\n");
    fprintf(f, "} UnicodeScriptEnum;\n\n");

    dumpNameTable(f, "unicode_script_name_table",
                    unicodeScriptName, SCRIPT_COUNT,
                    unicodeScriptShortName);

    dynamicBufferInitialize(dynamicBuffer);
#ifdef DUMP_TABLE_SIZE
    cwCount = 0;
    for(i = 0; i < 4; i++)
        cwLengthCount[i] = 0;
#endif
    for(i = 0; i <= CHARCODE_MAX;) {
        v = unicodeDb[i].script;
        j = i + 1;
        while (j <= CHARCODE_MAX && unicodeDb[j].script == v)
            j++;
        n = j - i;
        if (v == 0 && j == (CHARCODE_MAX + 1))
            break;
        //        printf("%05x %05x %d\n", i, n, v);
        n--;
#ifdef DUMP_TABLE_SIZE
        cwCount++;
        cwStart = dynamicBuffer->size;
#endif
        if (v == 0)
            type = 0;
        else
            type = 1;
        if (n < 96) {
            dynamicBufferPutc(dynamicBuffer, n | (type << 7));
        } else if (n < 96 + (1 << 12)) {
            n1 = n - 96;
            assert(n1 < (1 << 12));
            dynamicBufferPutc(dynamicBuffer, ((n1 >> 8) + 96) | (type << 7));
            dynamicBufferPutc(dynamicBuffer, n1);
        } else {
            n1 = n - (96 + (1 << 12));
            assert(n1 < (1 << 20));
            dynamicBufferPutc(dynamicBuffer, ((n1 >> 16) + 112) | (type << 7));
            dynamicBufferPutc(dynamicBuffer, n1 >> 8);
            dynamicBufferPutc(dynamicBuffer, n1);
        }
        if (type != 0)
            dynamicBufferPutc(dynamicBuffer, v);

#ifdef DUMP_TABLE_SIZE
        cwLengthCount[dynamicBuffer->size - cwStart - 1]++;
#endif
        i += n + 1;
    }
#ifdef DUMP_TABLE_SIZE
    printf("script: %d entries [", cwCount);
    for(i = 0; i < 4; i++)
        printf(" %d", cwLengthCount[i]);
    printf(" ], length=%d bytes\n", (int)dynamicBuffer->size);
#endif

    dumpByteTable(f, "unicode_script_table", dynamicBuffer->buffer, dynamicBuffer->size);

    dynamicBufferFree(dynamicBuffer);
}

void buildScriptExtensionTable(FILE *f)
{
    int i, j, n, n1, scriptExtensionLength;
    DynBuf dynamicBufferS, *dynamicBuffer = &dynamicBufferS;
#if defined(DUMP_TABLE_SIZE)
    int cwCount = 0;
#endif

    dynamicBufferInitialize(dynamicBuffer);
    for(i = 0; i <= CHARCODE_MAX;) {
        scriptExtensionLength = unicodeDb[i].scriptExtensionLength;
        j = i + 1;
        while (j <= CHARCODE_MAX &&
               unicodeDb[j].scriptExtensionLength == scriptExtensionLength &&
               !memcmp(unicodeDb[j].scriptExtension, unicodeDb[i].scriptExtension,
                       scriptExtensionLength)) {
            j++;
        }
        n = j - i;
#if defined(DUMP_TABLE_SIZE)
        cwCount++;
#endif
        n--;
        if (n < 128) {
            dynamicBufferPutc(dynamicBuffer, n);
        } else if (n < 128 + (1 << 14)) {
            n1 = n - 128;
            assert(n1 < (1 << 14));
            dynamicBufferPutc(dynamicBuffer, (n1 >> 8) + 128);
            dynamicBufferPutc(dynamicBuffer, n1);
        } else {
            n1 = n - (128 + (1 << 14));
            assert(n1 < (1 << 22));
            dynamicBufferPutc(dynamicBuffer, (n1 >> 16) + 128 + 64);
            dynamicBufferPutc(dynamicBuffer, n1 >> 8);
            dynamicBufferPutc(dynamicBuffer, n1);
        }
        dynamicBufferPutc(dynamicBuffer, scriptExtensionLength);
        for(j = 0; j < scriptExtensionLength; j++)
            dynamicBufferPutc(dynamicBuffer, unicodeDb[i].scriptExtension[j]);
        i += n + 1;
    }
#ifdef DUMP_TABLE_SIZE
    printf("script_ext: %d entries", cwCount);
    printf(", length=%d bytes\n", (int)dynamicBuffer->size);
#endif

    dumpByteTable(f, "unicode_script_ext_table", dynamicBuffer->buffer, dynamicBuffer->size);

    dynamicBufferFree(dynamicBuffer);
}

/* the following properties are synthetized so no table is necessary */
#define PROP_TABLE_COUNT PROP_ASCII

void buildPropertyListTable(FILE *f)
{
    int i;

    for(i = 0; i < PROP_TABLE_COUNT; i++) {
        if (i == PROP_ID_Start ||
            i == PROP_Case_Ignorable ||
            i == PROP_ID_Continue1 ||
            i == PROP_Soft_Dotted) {
            /* already generated */
        } else {
            buildPropertyTable(f, unicodePropertyName[i], i, FALSE);
        }
    }

    fprintf(f, "typedef enum {\n");
    for(i = 0; i < PROP_COUNT; i++)
        fprintf(f, "    UNICODE_PROP_%s,\n", unicodePropertyName[i]);
    fprintf(f, "    UNICODE_PROP_COUNT,\n");
    fprintf(f, "} UnicodePropertyEnum;\n\n");

    i = PROP_ASCII_Hex_Digit;
    dumpNameTable(f, "unicode_prop_name_table",
                    unicodePropertyName + i, PROP_XID_Start - i + 1,
                    unicodePropertyShortName + i);

    fprintf(f, "static const uint8_t * const unicode_prop_table[] = {\n");
    for(i = 0; i < PROP_TABLE_COUNT; i++) {
        fprintf(f, "    unicode_prop_%s_table,\n", unicodePropertyName[i]);
    }
    fprintf(f, "};\n\n");

    fprintf(f, "static const uint16_t unicode_prop_len_table[] = {\n");
    for(i = 0; i < PROP_TABLE_COUNT; i++) {
        fprintf(f, "    countof(unicode_prop_%s_table),\n", unicodePropertyName[i]);
    }
    fprintf(f, "};\n\n");
}

static BOOL isEmojiHairColor(uint32_t c)
{
    return (c >= 0x1F9B0 && c <= 0x1F9B3);
}

#define EMOJI_MOD_NONE   0
#define EMOJI_MOD_TYPE1  1
#define EMOJI_MOD_TYPE2  2
#define EMOJI_MOD_TYPE2D 3

static BOOL markZwjString(REStringList *sl, uint32_t *buffer, int length, int mod_type, int *modPosition,
                            int hourCyclePosition, BOOL markFlag)
{
    REString *p;
    int i, nMod, i0, i1, hourCycleCount, j;

#if 0
    if (markFlag)
        printf("mod_type=%d\n", mod_type);
#endif
    
    switch(mod_type) {
    case EMOJI_MOD_NONE:
        nMod = 1;
        break;
    case EMOJI_MOD_TYPE1:
        nMod = 5;
        break;
    case EMOJI_MOD_TYPE2:
        nMod = 25;
        break;
    case EMOJI_MOD_TYPE2D:
        nMod = 20;
        break;
    default:
        assert(0);
    }
    if (hourCyclePosition >= 0)
        hourCycleCount = 4;
    else
        hourCycleCount = 1;
    /* check that all the related strings are present */
    for(j = 0; j < hourCycleCount; j++) {
        for(i = 0; i < nMod; i++) {
            switch(mod_type) {
            case EMOJI_MOD_NONE:
                break;
            case EMOJI_MOD_TYPE1:
                buffer[modPosition[0]] = 0x1f3fb + i;
                break;
            case EMOJI_MOD_TYPE2:
            case EMOJI_MOD_TYPE2D:
                i0 = i / 5;
                i1 = i % 5;
                /* avoid identical values */
                if (mod_type == EMOJI_MOD_TYPE2D && i0 >= i1)
                    i0++;
                buffer[modPosition[0]] = 0x1f3fb + i0;
                buffer[modPosition[1]] = 0x1f3fb + i1;
                break;
            default:
                assert(0);
            }

            if (hourCyclePosition >= 0)
                buffer[hourCyclePosition] = 0x1F9B0 + j;
            
            p = reStringFind(sl, length, buffer, FALSE);
            if (!p)
                return FALSE;
            if (markFlag)
                p->flags |= 1;
        }
    }
    return TRUE;
}

static void zwjEncodeString(DynBuf *dynamicBuffer, const uint32_t *buffer, int length, int mod_type, int *modPosition,
                              int hourCyclePosition)
{
    int i, j;
    int c, code;
    uint32_t buf1[SEQ_MAX_LEN];
    
    j = 0;
    for(i = 0; i < length;) {
        c = buffer[i++];
        if (c >= 0x2000 && c <= 0x2fff) {
            code = c - 0x2000;
        } else if (c >= 0x1f000 && c <= 0x1ffff) {
            code = c - 0x1f000 + 0x1000;
        } else {
            assert(0);
        }
        if (i < length && isEmojiModifier(buffer[i])) {
            /* modifier */
            code |= (mod_type << 13);
            i++;
        }
        if (i < length && buffer[i] == 0xfe0f) {
            /* presentation selector present */
            code |= 0x8000;
            i++;
        }
        if (i < length) {
            /* zero width join */
            assert(buffer[i] == 0x200d);
            i++;
        }
        buf1[j++] = code;
    }
    dynamicBufferPutc(dynamicBuffer, j);
    for(i = 0; i < j; i++) {
        dynamicBufferPutc(dynamicBuffer, buf1[i]);
        dynamicBufferPutc(dynamicBuffer, buf1[i] >> 8);
    }
}

static void buildRgiEmojiZwjSequence(FILE *f, REStringList *sl)
{
    int modPosition[2], modCount, hairColorPosition, j, h;
    REString *p;
    uint32_t buffer[SEQ_MAX_LEN];
    DynBuf dynamicBuffer;

#if 0
    {
        for(h = 0; h < sl->hashSize; h++) {
            for(p = sl->hash_table[h]; p != NULL; p = p->next) {
                for(j = 0; j < p->length; j++)
                    printf(" %04x", p->buffer[j]);
                printf("\n");
            }
        }
        exit(0);
    }
#endif
    //    printf("rgi_emoji_zwj_sequence: n=%d\n", sl->n_strings);

    dynamicBufferInitialize(&dynamicBuffer);
    
    /* avoid duplicating strings with emoji modifiers or hair colors */
    for(h = 0; h < sl->hashSize; h++) {
        for(p = sl->hash_table[h]; p != NULL; p = p->next) {
            if (p->flags) /* already examined */
                continue;
            modCount = 0;
            hairColorPosition = -1;
            for(j = 0; j < p->length; j++) {
                if (isEmojiModifier(p->buffer[j])) {
                    assert(modCount < 2);
                    modPosition[modCount++] = j;
                } else if (isEmojiHairColor(p->buffer[j])) {
                    hairColorPosition = j;
                }
                buffer[j] = p->buffer[j];
            }
            
            if (modCount != 0 || hairColorPosition >= 0) {
                int mod_type;
                if (modCount == 0)
                    mod_type = EMOJI_MOD_NONE;
                else if (modCount == 1)
                    mod_type = EMOJI_MOD_TYPE1;
                else
                    mod_type = EMOJI_MOD_TYPE2;
                
                if (markZwjString(sl, buffer, p->length, mod_type, modPosition, hairColorPosition, FALSE)) {
                    markZwjString(sl, buffer, p->length, mod_type, modPosition, hairColorPosition, TRUE);
                } else if (mod_type == EMOJI_MOD_TYPE2) {
                    mod_type = EMOJI_MOD_TYPE2D;
                    if (markZwjString(sl, buffer, p->length, mod_type, modPosition, hairColorPosition, FALSE)) {
                        markZwjString(sl, buffer, p->length, mod_type, modPosition, hairColorPosition, TRUE);
                    } else {
                        dumpString("not_found", (int *)p->buffer, p->length);
                        goto keep;
                    }
                }
                if (hairColorPosition >= 0)
                    buffer[hairColorPosition] = 0x1f9b0;
                /* encode the string */
                zwjEncodeString(&dynamicBuffer, buffer, p->length, mod_type, modPosition, hairColorPosition);
            } else {
            keep:
                zwjEncodeString(&dynamicBuffer, buffer, p->length, EMOJI_MOD_NONE, NULL, -1);
            }
        }
    }
    
    /* Encode */
    dumpByteTable(f, "unicode_rgi_emoji_zwj_sequence", dynamicBuffer.buffer, dynamicBuffer.size);

    dynamicBufferFree(&dynamicBuffer);
}

void buildSequencePropertyListTable(FILE *f)
{
    int i;
    fprintf(f, "typedef enum {\n");
    for(i = 0; i < SEQUENCE_PROP_COUNT; i++)
        fprintf(f, "    UNICODE_SEQUENCE_PROP_%s,\n", unicodeSequencePropertyName[i]);
    fprintf(f, "    UNICODE_SEQUENCE_PROP_COUNT,\n");
    fprintf(f, "} UnicodeSequencePropertyEnum;\n\n");

    dumpNameTable(f, "unicode_sequence_prop_name_table",
                    unicodeSequencePropertyName, SEQUENCE_PROP_COUNT, NULL);

    dumpByteTable(f, "unicode_rgi_emoji_tag_sequence", rgiEmojiTagSequence.buffer, rgiEmojiTagSequence.size);

    buildRgiEmojiZwjSequence(f, &rgiEmojiZwjSequence);
}

#ifdef USE_TEST
int checkConv(uint32_t *result, uint32_t c, int convType)
{
    return lreCaseConv(result, c, convType);
}

void checkCaseConv(void)
{
    CCInfo *tab = unicodeDb;
    uint32_t result[3];
    int l, error;
    CCInfo ciS, *ci1, *ci = &ciS;
    int code;

    for(code = 0; code <= CHARCODE_MAX; code++) {
        ci1 = &tab[code];
        *ci = *ci1;
        if (ci->l_len == 0) {
            ci->l_len = 1;
            ci->lData[0] = code;
        }
        if (ci->uLength == 0) {
            ci->uLength = 1;
            ci->uData[0] = code;
        }
        if (ci->fLength == 0) {
            ci->fLength = 1;
            ci->f_data[0] = code;
        }

        error = 0;
        l = checkConv(result, code, 0);
        if (l != ci->uLength || tabcmp((int *)result, ci->uData, l)) {
            printf("ERROR: L\n");
            error++;
        }
        l = checkConv(result, code, 1);
        if (l != ci->l_len || tabcmp((int *)result, ci->lData, l)) {
            printf("ERROR: U\n");
            error++;
        }
        l = checkConv(result, code, 2);
        if (l != ci->fLength || tabcmp((int *)result, ci->f_data, l)) {
            printf("ERROR: F\n");
            error++;
        }
        if (error) {
            dumpCcInfo(ci, code);
            exit(1);
        }
    }
}

#ifdef PROFILE
static int64_t getTimeNanoseconds(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}
#endif


void check_flags(void)
{
    int c;
    BOOL flagReference, flag;
    for(c = 0; c <= CHARCODE_MAX; c++) {
        flagReference = getProperty(c, PROP_Cased);
        flag = !!lreIsCased(c);
        if (flag != flagReference) {
            printf("ERROR: c=%05x cased=%d ref=%d\n",
                   c, flag, flagReference);
            exit(1);
        }

        flagReference = getProperty(c, PROP_Case_Ignorable);
        flag = !!lreIsCaseIgnorable(c);
        if (flag != flagReference) {
            printf("ERROR: c=%05x case_ignorable=%d ref=%d\n",
                   c, flag, flagReference);
            exit(1);
        }

        flagReference = getProperty(c, PROP_ID_Start);
        flag = !!lreIsIdStart(c);
        if (flag != flagReference) {
            printf("ERROR: c=%05x id_start=%d ref=%d\n",
                   c, flag, flagReference);
            exit(1);
        }

        flagReference = getProperty(c, PROP_ID_Continue);
        flag = !!lreIsIdContinue(c);
        if (flag != flagReference) {
            printf("ERROR: c=%05x id_cont=%d ref=%d\n",
                   c, flag, flagReference);
            exit(1);
        }
    }
#ifdef PROFILE
    {
        int64_t ti, count;
        ti = getTimeNanoseconds();
        count = 0;
        for(c = 0x20; c <= 0xffff; c++) {
            flagReference = getProperty(c, PROP_ID_Start);
            flag = !!lreIsIdStart(c);
            assert(flag == flagReference);
            count++;
        }
        ti = getTimeNanoseconds() - ti;
        printf("flags time=%0.1f ns/char\n",
               (double)ti / count);
    }
#endif
}

#endif

#define CC_BLOCK_LEN 32

void buildCcTable(FILE *f)
{
    // Compress combining class table
    // see: https://www.unicode.org/reports/tr44/#Canonical_Combining_Class_Values
    int i, cc, n, type, n1, blockEndPosition;
    DynBuf dynamicBufferS, *dynamicBuffer = &dynamicBufferS;
    DynBuf dbuf1S, *dbuf1 = &dbuf1S;
#if defined(DUMP_CC_TABLE) || defined(DUMP_TABLE_SIZE)
    int cwLengthTable[3], cwStart, ccTableLength;
#endif
    uint32_t v;

    dynamicBufferInitialize(dynamicBuffer);
    dynamicBufferInitialize(dbuf1);
#if defined(DUMP_CC_TABLE) || defined(DUMP_TABLE_SIZE)
    ccTableLength = 0;
    for(i = 0; i < countof(cwLengthTable); i++)
        cwLengthTable[i] = 0;
#endif
    blockEndPosition = CC_BLOCK_LEN;
    for(i = 0; i <= CHARCODE_MAX;) {
        cc = unicodeDb[i].combiningClass;
        assert(cc <= 255);
        /* check increasing values */
        n = 1;
        while ((i + n) <= CHARCODE_MAX &&
               unicodeDb[i + n].combiningClass == (cc + n))
            n++;
        if (n >= 2) {
            type = 1;
        } else {
            type = 0;
            n = 1;
            while ((i + n) <= CHARCODE_MAX &&
                   unicodeDb[i + n].combiningClass == cc)
                n++;
        }
        /* no need to encode the last run */
        if (cc == 0 && (i + n - 1) == CHARCODE_MAX)
            break;
#ifdef DUMP_CC_TABLE
        printf("%05x %6d %d %d\n", i, n, type, cc);
#endif
        if (type == 0) {
            if (cc == 0)
                type = 2;
            else if (cc == 230)
                type = 3;
        }
        n1 = n - 1;

        /* add an entry to the index if necessary */
        if (dynamicBuffer->size >= blockEndPosition) {
            v = i | ((dynamicBuffer->size - blockEndPosition) << 21);
            dynamicBufferPutc(dbuf1, v);
            dynamicBufferPutc(dbuf1, v >> 8);
            dynamicBufferPutc(dbuf1, v >> 16);
            blockEndPosition += CC_BLOCK_LEN;
        }
#if defined(DUMP_CC_TABLE) || defined(DUMP_TABLE_SIZE)
        cwStart = dynamicBuffer->size;
#endif
        /* Compressed run length encoding:
           - 2 high order bits are combining class type
           -         0:0, 1:230, 2:extra byte linear progression, 3:extra byte
           - 00..2F: range length (add 1)
           - 30..37: 3-bit range-length + 1 extra byte
           - 38..3F: 3-bit range-length + 2 extra byte
         */
        if (n1 < 48) {
            dynamicBufferPutc(dynamicBuffer, n1 | (type << 6));
        } else if (n1 < 48 + (1 << 11)) {
            n1 -= 48;
            dynamicBufferPutc(dynamicBuffer, ((n1 >> 8) + 48) | (type << 6));
            dynamicBufferPutc(dynamicBuffer, n1);
        } else {
            n1 -= 48 + (1 << 11);
            assert(n1 < (1 << 20));
            dynamicBufferPutc(dynamicBuffer, ((n1 >> 16) + 56) | (type << 6));
            dynamicBufferPutc(dynamicBuffer, n1 >> 8);
            dynamicBufferPutc(dynamicBuffer, n1);
        }
#if defined(DUMP_CC_TABLE) || defined(DUMP_TABLE_SIZE)
        cwLengthTable[dynamicBuffer->size - cwStart - 1]++;
        ccTableLength++;
#endif
        if (type == 0 || type == 1)
            dynamicBufferPutc(dynamicBuffer, cc);
        i += n;
    }

    /* last index entry */
    v = i;
    dynamicBufferPutc(dbuf1, v);
    dynamicBufferPutc(dbuf1, v >> 8);
    dynamicBufferPutc(dbuf1, v >> 16);

    dumpByteTable(f, "unicode_cc_table", dynamicBuffer->buffer, dynamicBuffer->size);
    dumpIndexTable(f, "unicode_cc_index", dbuf1->buffer, dbuf1->size);

#if defined(DUMP_CC_TABLE) || defined(DUMP_TABLE_SIZE)
    printf("CC table: size=%d (%d entries) [",
           (int)(dynamicBuffer->size + dbuf1->size),
           ccTableLength);
    for(i = 0; i < countof(cwLengthTable); i++)
        printf(" %d", cwLengthTable[i]);
    printf(" ]\n");
#endif
    dynamicBufferFree(dynamicBuffer);
    dynamicBufferFree(dbuf1);
}

/* maximum length of decomposition: 18 chars (1), then 8 */
#ifndef USE_TEST
typedef enum {
    DECOMP_TYPE_C1, /* 16 bit char */
    DECOMP_TYPE_L1, /* 16 bit char table */
    DECOMP_TYPE_L2,
    DECOMP_TYPE_L3,
    DECOMP_TYPE_L4,
    DECOMP_TYPE_L5, /* XXX: not used */
    DECOMP_TYPE_L6, /* XXX: could remove */
    DECOMP_TYPE_L7, /* XXX: could remove */
    DECOMP_TYPE_LL1, /* 18 bit char table */
    DECOMP_TYPE_LL2,
    DECOMP_TYPE_S1, /* 8 bit char table */
    DECOMP_TYPE_S2,
    DECOMP_TYPE_S3,
    DECOMP_TYPE_S4,
    DECOMP_TYPE_S5,
    DECOMP_TYPE_I1, /* increment 16 bit char value */
    DECOMP_TYPE_I2_0,
    DECOMP_TYPE_I2_1,
    DECOMP_TYPE_I3_1,
    DECOMP_TYPE_I3_2,
    DECOMP_TYPE_I4_1,
    DECOMP_TYPE_I4_2,
    DECOMP_TYPE_B1, /* 16 bit base + 8 bit offset */
    DECOMP_TYPE_B2,
    DECOMP_TYPE_B3,
    DECOMP_TYPE_B4,
    DECOMP_TYPE_B5,
    DECOMP_TYPE_B6,
    DECOMP_TYPE_B7,
    DECOMP_TYPE_B8,
    DECOMP_TYPE_B18,
    DECOMP_TYPE_LS2,
    DECOMP_TYPE_PAT3,
    DECOMP_TYPE_S2_UL,
    DECOMP_TYPE_LS2_UL,
} DecompTypeEnum;
#endif

const char *decompTypeString[] = {
    "C1",
    "L1",
    "L2",
    "L3",
    "L4",
    "L5",
    "L6",
    "L7",
    "LL1",
    "LL2",
    "S1",
    "S2",
    "S3",
    "S4",
    "S5",
    "I1",
    "I2_0",
    "I2_1",
    "I3_1",
    "I3_2",
    "I4_1",
    "I4_2",
    "B1",
    "B2",
    "B3",
    "B4",
    "B5",
    "B6",
    "B7",
    "B8",
    "B18",
    "LS2",
    "PAT3",
    "S2_UL",
    "LS2_UL",
};

const int decompIncrTable[4][4] = {
    { DECOMP_TYPE_I1, 0, -1 },
    { DECOMP_TYPE_I2_0, 0, 1, -1 },
    { DECOMP_TYPE_I3_1, 1, 2, -1 },
    { DECOMP_TYPE_I4_1, 1, 2, -1 },
};

/*
  entry size:
  type   bits
  code   18
  len    7
  compat 1
  type   5
  index  16
  total  47
*/

typedef struct {
    int code;
    uint8_t length;
    uint8_t type;
    uint8_t cLength;
    uint16_t cMinimum;
    uint16_t dataIndex;
    int cost; /* size in bytes from this entry to the end */
} DecompEntry;

int getDecompRunSize(const DecompEntry *de)
{
    int s;
    s = 6;
    if (de->type <= DECOMP_TYPE_C1) {
        /* nothing more */
    } else if (de->type <= DECOMP_TYPE_L7) {
        s += de->length * de->cLength * 2;
    } else if (de->type <= DECOMP_TYPE_LL2) {
        /* 18 bits per char */
        s += (de->length * de->cLength * 18 + 7) / 8;
    } else if (de->type <= DECOMP_TYPE_S5) {
        s += de->length * de->cLength;
    } else if (de->type <= DECOMP_TYPE_I4_2) {
        s += de->cLength * 2;
    } else if (de->type <= DECOMP_TYPE_B18) {
        s += 2 + de->length * de->cLength;
    } else if (de->type <= DECOMP_TYPE_LS2) {
        s += de->length * 3;
    } else if (de->type <= DECOMP_TYPE_PAT3) {
        s += 4 + de->length * 2;
    } else if (de->type <= DECOMP_TYPE_S2_UL) {
        s += de->length;
    } else if (de->type <= DECOMP_TYPE_LS2_UL) {
        s += (de->length / 2) * 3;
    } else {
        abort();
    }
    return s;
}

static const uint16_t unicodeShortTable[2] = { 0x2044, 0x2215 };

/* return -1 if not found */
int getShortCode(int c)
{
    int i;
    if (c < 0x80) {
        return c;
    } else if (c >= 0x300 && c < 0x350) {
        return c - 0x300 + 0x80;
    } else {
        for(i = 0; i < countof(unicodeShortTable); i++) {
            if (c == unicodeShortTable[i])
                return i + 0x80 + 0x50;
        }
        return -1;
    }
}

static BOOL isShort(int code)
{
    return getShortCode(code) >= 0;
}

static BOOL isShortTable(const int *tab, int length)
{
    int i;
    for(i = 0; i < length; i++) {
        if (!isShort(tab[i]))
            return FALSE;
    }
    return TRUE;
}

static BOOL is16bit(const int *tab, int length)
{
    int i;
    for(i = 0; i < length; i++) {
        if (tab[i] > 0xffff)
            return FALSE;
    }
    return TRUE;
}

static uint32_t toLowerSimple(uint32_t c)
{
    /* Latin1 and Cyrillic */
    if (c < 0x100 || (c >= 0x410 && c <= 0x42f))
        c += 0x20;
    else
        c++;
    return c;
}

/* select best encoding with dynamic programming */
void findDecompRun(DecompEntry *tableDe, int i)
{
    DecompEntry deS, *de = &deS;
    CCInfo *ci, *ci1, *ci2;
    int l, j, n, lengthMaximum;

    ci = &unicodeDb[i];
    l = ci->decompLength;
    if (l == 0) {
        tableDe[i].cost = tableDe[i + 1].cost;
        return;
    }

    /* the offset for the compose table has only 6 bits, so we must
       limit if it can be used by the compose table */
    if (!ci->isCompat && !ci->isExcluded && l == 2)
        lengthMaximum = 64;
    else
        lengthMaximum = 127;

    tableDe[i].cost = 0x7fffffff;

    if (!is16bit(ci->decompData, l)) {
        assert(l <= 2);

        n = 1;
        for(;;) {
            de->code = i;
            de->length = n;
            de->type = DECOMP_TYPE_LL1 + l - 1;
            de->cLength = l;
            de->cost = getDecompRunSize(de) + tableDe[i + n].cost;
            if (de->cost < tableDe[i].cost) {
                tableDe[i] = *de;
            }
            if (!((i + n) <= CHARCODE_MAX && n < lengthMaximum))
                break;
            ci1 = &unicodeDb[i + n];
            /* Note: we accept a hole */
            if (!(ci1->decompLength == 0 ||
                  (ci1->decompLength == l &&
                   ci1->isCompat == ci->isCompat)))
                break;
            n++;
        }
        return;
    }

    if (l <= 7) {
        n = 1;
        for(;;) {
            de->code = i;
            de->length = n;
            if (l == 1 && n == 1) {
                de->type = DECOMP_TYPE_C1;
            } else {
                assert(l <= 8);
                de->type = DECOMP_TYPE_L1 + l - 1;
            }
            de->cLength = l;
            de->cost = getDecompRunSize(de) + tableDe[i + n].cost;
            if (de->cost < tableDe[i].cost) {
                tableDe[i] = *de;
            }

            if (!((i + n) <= CHARCODE_MAX && n < lengthMaximum))
                break;
            ci1 = &unicodeDb[i + n];
            /* Note: we accept a hole */
            if (!(ci1->decompLength == 0 ||
                  (ci1->decompLength == l &&
                   ci1->isCompat == ci->isCompat &&
                   is16bit(ci1->decompData, l))))
                break;
            n++;
        }
    }

    if (l <= 8 || l == 18) {
        int cMinimum, cMaximum, c;
        cMinimum = cMaximum = -1;
        n = 1;
        for(;;) {
            ci1 = &unicodeDb[i + n - 1];
            for(j = 0; j < l; j++) {
                c = ci1->decompData[j];
                if (c == 0x20) {
                    /* we accept space for Arabic */
                } else if (cMinimum == -1) {
                    cMinimum = cMaximum = c;
                } else {
                    cMinimum = minimumInt(cMinimum, c);
                    cMaximum = maximumInt(cMaximum, c);
                }
            }
            if ((cMaximum - cMinimum) > 254)
                break;
            de->code = i;
            de->length = n;
            if (l == 18)
                de->type = DECOMP_TYPE_B18;
            else
                de->type = DECOMP_TYPE_B1 + l - 1;
            de->cLength = l;
            de->cMinimum = cMinimum;
            de->cost = getDecompRunSize(de) + tableDe[i + n].cost;
            if (de->cost < tableDe[i].cost) {
                tableDe[i] = *de;
            }
            if (!((i + n) <= CHARCODE_MAX && n < lengthMaximum))
                break;
            ci1 = &unicodeDb[i + n];
            if (!(ci1->decompLength == l &&
                  ci1->isCompat == ci->isCompat))
                break;
            n++;
        }
    }

    /* find an ascii run */
    if (l <= 5 && isShortTable(ci->decompData, l)) {
        n = 1;
        for(;;) {
            de->code = i;
            de->length = n;
            de->type = DECOMP_TYPE_S1 + l - 1;
            de->cLength = l;
            de->cost = getDecompRunSize(de) + tableDe[i + n].cost;
            if (de->cost < tableDe[i].cost) {
                tableDe[i] = *de;
            }

            if (!((i + n) <= CHARCODE_MAX && n < lengthMaximum))
                break;
            ci1 = &unicodeDb[i + n];
            /* Note: we accept a hole */
            if (!(ci1->decompLength == 0 ||
                  (ci1->decompLength == l &&
                   ci1->isCompat == ci->isCompat &&
                   isShortTable(ci1->decompData, l))))
                break;
            n++;
        }
    }

    /* check if a single char is increasing */
    if (l <= 4) {
        int idx1, index;

        for(idx1 = 1; (index = decompIncrTable[l - 1][idx1]) >= 0; idx1++) {
            n = 1;
            for(;;) {
                de->code = i;
                de->length = n;
                de->type = decompIncrTable[l - 1][0] + idx1 - 1;
                de->cLength = l;
                de->cost = getDecompRunSize(de) + tableDe[i + n].cost;
                if (de->cost < tableDe[i].cost) {
                    tableDe[i] = *de;
                }

                if (!((i + n) <= CHARCODE_MAX && n < lengthMaximum))
                    break;
                ci1 = &unicodeDb[i + n];
                if (!(ci1->decompLength == l &&
                      ci1->isCompat == ci->isCompat))
                    goto next1;
                for(j = 0; j < l; j++) {
                    if (j == index) {
                        if (ci1->decompData[j] != ci->decompData[j] + n)
                            goto next1;
                    } else {
                        if (ci1->decompData[j] != ci->decompData[j])
                            goto next1;
                    }
                }
                n++;
            }
        next1: ;
        }
    }

    if (l == 3) {
        n = 1;
        for(;;) {
            de->code = i;
            de->length = n;
            de->type = DECOMP_TYPE_PAT3;
            de->cLength = l;
            de->cost = getDecompRunSize(de) + tableDe[i + n].cost;
            if (de->cost < tableDe[i].cost) {
                tableDe[i] = *de;
            }
            if (!((i + n) <= CHARCODE_MAX && n < lengthMaximum))
                break;
            ci1 = &unicodeDb[i + n];
            if (!(ci1->decompLength == l &&
                  ci1->isCompat == ci->isCompat &&
                  ci1->decompData[1] <= 0xffff &&
                  ci1->decompData[0] == ci->decompData[0] &&
                  ci1->decompData[l - 1] == ci->decompData[l - 1]))
                break;
            n++;
        }
    }

    if (l == 2 && isShort(ci->decompData[1])) {
        n = 1;
        for(;;) {
            de->code = i;
            de->length = n;
            de->type = DECOMP_TYPE_LS2;
            de->cLength = l;
            de->cost = getDecompRunSize(de) + tableDe[i + n].cost;
            if (de->cost < tableDe[i].cost) {
                tableDe[i] = *de;
            }
            if (!((i + n) <= CHARCODE_MAX && n < lengthMaximum))
                break;
            ci1 = &unicodeDb[i + n];
            if (!(ci1->decompLength == 0 ||
                  (ci1->decompLength == l &&
                   ci1->isCompat == ci->isCompat &&
                   ci1->decompData[0] <= 0xffff &&
                   isShort(ci1->decompData[1]))))
                break;
            n++;
        }
    }

    if (l == 2) {
        BOOL is16bit;

        n = 0;
        is16bit = FALSE;
        for(;;) {
            if (!((i + n + 1) <= CHARCODE_MAX && n + 2 <= lengthMaximum))
                break;
            ci1 = &unicodeDb[i + n];
            if (!(ci1->decompLength == l &&
                  ci1->isCompat == ci->isCompat &&
                  isShort(ci1->decompData[1])))
                break;
            if (!is16bit && !isShort(ci1->decompData[0]))
                is16bit = TRUE;
            ci2 = &unicodeDb[i + n + 1];
            if (!(ci2->decompLength == l &&
                  ci2->isCompat == ci->isCompat &&
                  ci2->decompData[0] == toLowerSimple(ci1->decompData[0])  &&
                  ci2->decompData[1] == ci1->decompData[1]))
                break;
            n += 2;
            de->code = i;
            de->length = n;
            de->type = DECOMP_TYPE_S2_UL + is16bit;
            de->cLength = l;
            de->cost = getDecompRunSize(de) + tableDe[i + n].cost;
            if (de->cost < tableDe[i].cost) {
                tableDe[i] = *de;
            }
        }
    }
}

void put16(uint8_t *dataBuffer, int *pidx, uint16_t c)
{
    int index;
    index = *pidx;
    dataBuffer[index++] = c;
    dataBuffer[index++] = c >> 8;
    *pidx = index;
}

void addDecompData(uint8_t *dataBuffer, int *pidx, DecompEntry *de)
{
    int i, j, index, c;
    CCInfo *ci;

    index = *pidx;
    de->dataIndex = index;
    if (de->type <= DECOMP_TYPE_C1) {
        ci = &unicodeDb[de->code];
        assert(ci->decompLength == 1);
        de->dataIndex = ci->decompData[0];
    } else if (de->type <= DECOMP_TYPE_L7) {
        for(i = 0; i < de->length; i++) {
            ci = &unicodeDb[de->code + i];
            for(j = 0; j < de->cLength; j++) {
                if (ci->decompLength == 0)
                    c = 0;
                else
                    c = ci->decompData[j];
                put16(dataBuffer, &index,  c);
            }
        }
    } else if (de->type <= DECOMP_TYPE_LL2) {
        int n, p, k;
        n = (de->length * de->cLength * 18 + 7) / 8;
        p = de->length * de->cLength * 2;
        memset(dataBuffer + index, 0, n);
        k = 0;
        for(i = 0; i < de->length; i++) {
            ci = &unicodeDb[de->code + i];
            for(j = 0; j < de->cLength; j++) {
                if (ci->decompLength == 0)
                    c = 0;
                else
                    c = ci->decompData[j];
                dataBuffer[index + k * 2] = c;
                dataBuffer[index + k * 2 + 1] = c >> 8;
                dataBuffer[index + p + (k / 4)] |= (c >> 16) << ((k % 4) * 2);
                k++;
            }
        }
        index += n;
    } else if (de->type <= DECOMP_TYPE_S5) {
        for(i = 0; i < de->length; i++) {
            ci = &unicodeDb[de->code + i];
            for(j = 0; j < de->cLength; j++) {
                if (ci->decompLength == 0)
                    c = 0;
                else
                    c = ci->decompData[j];
                c = getShortCode(c);
                assert(c >= 0);
                dataBuffer[index++] = c;
            }
        }
    } else if (de->type <= DECOMP_TYPE_I4_2) {
        ci = &unicodeDb[de->code];
        assert(ci->decompLength == de->cLength);
        for(j = 0; j < de->cLength; j++)
            put16(dataBuffer, &index, ci->decompData[j]);
    } else if (de->type <= DECOMP_TYPE_B18) {
        c = de->cMinimum;
        dataBuffer[index++] = c;
        dataBuffer[index++] = c >> 8;
        for(i = 0; i < de->length; i++) {
            ci = &unicodeDb[de->code + i];
            for(j = 0; j < de->cLength; j++) {
                assert(ci->decompLength == de->cLength);
                c = ci->decompData[j];
                if (c == 0x20) {
                    c = 0xff;
                } else {
                    c -= de->cMinimum;
                    assert((uint32_t)c <= 254);
                }
                dataBuffer[index++] = c;
            }
        }
    } else if (de->type <= DECOMP_TYPE_LS2) {
        assert(de->cLength == 2);
        for(i = 0; i < de->length; i++) {
            ci = &unicodeDb[de->code + i];
            if (ci->decompLength == 0)
                c = 0;
            else
                c = ci->decompData[0];
            put16(dataBuffer, &index,  c);

            if (ci->decompLength == 0)
                c = 0;
            else
                c = ci->decompData[1];
            c = getShortCode(c);
            assert(c >= 0);
            dataBuffer[index++] = c;
        }
    } else if (de->type <= DECOMP_TYPE_PAT3) {
        ci = &unicodeDb[de->code];
        assert(ci->decompLength == 3);
        put16(dataBuffer, &index,  ci->decompData[0]);
        put16(dataBuffer, &index,  ci->decompData[2]);
        for(i = 0; i < de->length; i++) {
            ci = &unicodeDb[de->code + i];
            assert(ci->decompLength == 3);
            put16(dataBuffer, &index,  ci->decompData[1]);
        }
    } else if (de->type <= DECOMP_TYPE_S2_UL) {
        for(i = 0; i < de->length; i += 2) {
            ci = &unicodeDb[de->code + i];
            c = ci->decompData[0];
            c = getShortCode(c);
            assert(c >= 0);
            dataBuffer[index++] = c;
            c = ci->decompData[1];
            c = getShortCode(c);
            assert(c >= 0);
            dataBuffer[index++] = c;
        }
    } else if (de->type <= DECOMP_TYPE_LS2_UL) {
        for(i = 0; i < de->length; i += 2) {
            ci = &unicodeDb[de->code + i];
            c = ci->decompData[0];
            put16(dataBuffer, &index,  c);
            c = ci->decompData[1];
            c = getShortCode(c);
            assert(c >= 0);
            dataBuffer[index++] = c;
        }
    } else {
        abort();
    }
    *pidx = index;
}

#if 0
void dumpLargeChar(void)
{
    int i, j;
    for(i = 0; i <= CHARCODE_MAX; i++) {
        CCInfo *ci = &unicodeDb[i];
        for(j = 0; j < ci->decompLength; j++) {
            if (ci->decompData[j] > 0xffff)
                printf("%05x\n", ci->decompData[j]);
        }
    }
}
#endif

void buildComposeTable(FILE *f, const DecompEntry *tableDe);

void buildDecomposeTable(FILE *f)
{
    int i, arrayLength, codeMaximum, data_len, count;
    DecompEntry *tableDe, deS, *de = &deS;
    uint8_t *dataBuffer;

    codeMaximum = CHARCODE_MAX;

    tableDe = mallocz((codeMaximum + 2) * sizeof(*tableDe));

    for(i = codeMaximum; i >= 0; i--) {
        findDecompRun(tableDe, i);
    }

    /* build the data buffer */
    dataBuffer = malloc(100000);
    data_len = 0;
    arrayLength = 0;
    for(i = 0; i <= codeMaximum; i++) {
        de = &tableDe[i];
        if (de->length != 0) {
            addDecompData(dataBuffer, &data_len, de);
            i += de->length - 1;
            arrayLength++;
        }
    }

#ifdef DUMP_DECOMP_TABLE
    /* dump */
    {
        int size, size1;

        printf("START LEN   TYPE  L C SIZE\n");
        size = 0;
        for(i = 0; i <= codeMaximum; i++) {
            de = &tableDe[i];
            if (de->length != 0) {
                size1 = getDecompRunSize(de);
                printf("%05x %3d %6s %2d %1d %4d\n", i, de->length,
                       decompTypeString[de->type], de->cLength,
                       unicodeDb[i].isCompat, size1);
                i += de->length - 1;
                size += size1;
            }
        }

        printf("array_len=%d estimated size=%d bytes actual=%d bytes\n",
               arrayLength, size, arrayLength * 6 + data_len);
    }
#endif

    totalTables++;
    totalTableBytes += arrayLength * sizeof(uint32_t);
    fprintf(f, "static const uint32_t unicode_decomp_table1[%d] = {", arrayLength);
    count = 0;
    for(i = 0; i <= codeMaximum; i++) {
        de = &tableDe[i];
        if (de->length != 0) {
            uint32_t v;
            if (count++ % 4 == 0)
                fprintf(f, "\n   ");
            v = (de->code << (32 - 18)) |
                (de->length << (32 - 18 - 7)) |
                (de->type << (32 - 18 - 7 - 6)) |
                unicodeDb[de->code].isCompat;
            fprintf(f, " 0x%08x,", v);
            i += de->length - 1;
        }
    }
    fprintf(f, "\n};\n\n");

    totalTables++;
    totalTableBytes += arrayLength * sizeof(uint16_t);
    fprintf(f, "static const uint16_t unicode_decomp_table2[%d] = {", arrayLength);
    count = 0;
    for(i = 0; i <= codeMaximum; i++) {
        de = &tableDe[i];
        if (de->length != 0) {
            if (count++ % 8 == 0)
                fprintf(f, "\n   ");
            fprintf(f, " 0x%04x,", de->dataIndex);
            i += de->length - 1;
        }
    }
    fprintf(f, "\n};\n\n");

    totalTables++;
    totalTableBytes += data_len;
    fprintf(f, "static const uint8_t unicode_decomp_data[%d] = {", data_len);
    for(i = 0; i < data_len; i++) {
        if (i % 8 == 0)
            fprintf(f, "\n   ");
        fprintf(f, " 0x%02x,", dataBuffer[i]);
    }
    fprintf(f, "\n};\n\n");

    buildComposeTable(f, tableDe);

    free(dataBuffer);

    free(tableDe);
}

typedef struct {
    uint32_t c[2];
    uint32_t p;
} ComposeEntry;

#define COMPOSE_LEN_MAX 10000

static int ceCompare(const void *p1, const void *p2)
{
    const ComposeEntry *ce1 = p1;
    const ComposeEntry *ce2 = p2;
    int i;

    for(i = 0; i < 2; i++) {
        if (ce1->c[i] < ce2->c[i])
            return -1;
        else if (ce1->c[i] > ce2->c[i])
            return 1;
    }
    return 0;
}


static int getDecompPosition(const DecompEntry *tableDe, int c)
{
    int i, v, k;
    const DecompEntry *de;

    k = 0;
    for(i = 0; i <= CHARCODE_MAX; i++) {
        de = &tableDe[i];
        if (de->length != 0) {
            if (c >= de->code && c < de->code + de->length) {
                v = c - de->code;
                assert(v < 64);
                v |= k << 6;
                assert(v < 65536);
                return v;
            }
            i += de->length - 1;
            k++;
        }
    }
    return -1;
}

void buildComposeTable(FILE *f, const DecompEntry *tableDe)
{
    int i, v, tableCeLength;
    ComposeEntry *ce, *tableCe;

    tableCe = malloc(sizeof(*tableCe) * COMPOSE_LEN_MAX);
    tableCeLength = 0;
    for(i = 0; i <= CHARCODE_MAX; i++) {
        CCInfo *ci = &unicodeDb[i];
        if (ci->decompLength == 2 && !ci->isCompat &&
            !ci->isExcluded) {
            assert(tableCeLength < COMPOSE_LEN_MAX);
            ce = &tableCe[tableCeLength++];
            ce->c[0] = ci->decompData[0];
            ce->c[1] = ci->decompData[1];
            ce->p = i;
        }
    }
    qsort(tableCe, tableCeLength, sizeof(*tableCe), ceCompare);

#if 0
    {
        printf("tab_ce_len=%d\n", tableCeLength);
        for(i = 0; i < tableCeLength; i++) {
            ce = &tableCe[i];
            printf("%05x %05x %05x\n", ce->c[0], ce->c[1], ce->p);
        }
    }
#endif

    totalTables++;
    totalTableBytes += tableCeLength * sizeof(uint16_t);
    fprintf(f, "static const uint16_t unicode_comp_table[%u] = {", tableCeLength);
    for(i = 0; i < tableCeLength; i++) {
        if (i % 8 == 0)
            fprintf(f, "\n   ");
        v = getDecompPosition(tableDe, tableCe[i].p);
        if (v < 0) {
            printf("ERROR: entry for c=%04x not found\n",
                   tableCe[i].p);
            exit(1);
        }
        fprintf(f, " 0x%04x,", v);
    }
    fprintf(f, "\n};\n\n");

    free(tableCe);
}

#ifdef USE_TEST
void checkDecomposeTable(void)
{
    int c;
    CCInfo *ci;
    int result[UNICODE_DECOMP_LEN_MAX], *ref;
    int length, referenceLength, isCompat;

    for(isCompat = 0; isCompat <= 1; isCompat++) {
        for(c = 0; c < CHARCODE_MAX; c++) {
            ci = &unicodeDb[c];
            referenceLength = ci->decompLength;
            ref = ci->decompData;
            if (!isCompat && ci->isCompat) {
                referenceLength = 0;
            }
            length = unicodeDecompChar((uint32_t *)result, c, isCompat);
            if (length != referenceLength ||
                tabcmp(result, ref, referenceLength) != 0) {
                printf("ERROR c=%05x compat=%d\n", c, isCompat);
                dumpString("res", result, length);
                dumpString("ref", ref, referenceLength);
                exit(1);
            }
        }
    }
}

void checkComposeTable(void)
{
    int i, p;
    /* XXX: we don't test all the cases */

    for(i = 0; i <= CHARCODE_MAX; i++) {
        CCInfo *ci = &unicodeDb[i];
        if (ci->decompLength == 2 && !ci->isCompat &&
            !ci->isExcluded) {
            p = unicodeComposePair(ci->decompData[0], ci->decompData[1]);
            if (p != i) {
                printf("ERROR compose: c=%05x %05x -> %05x ref=%05x\n",
                       ci->decompData[0], ci->decompData[1], p, i);
                exit(1);
            }
        }
    }



}

#endif



#ifdef USE_TEST

void checkString(const char *msg, int number, const int *inBuffer, int inLength,
               const int *buf1, int len1,
               const int *buf2, int len2)
{
    if (len1 != len2 || tabcmp(buf1, buf2, len1) != 0) {
        printf("%d: ERROR %s:\n", number, msg);
        dumpString(" in", inBuffer, inLength);
        dumpString("res", buf1, len1);
        dumpString("ref", buf2, len2);
        exit(1);
    }
}

void checkCcTable(void)
{
    int cc, ccReference, c;

    for(c = 0; c <= CHARCODE_MAX; c++) {
        ccReference = unicodeDb[c].combiningClass;
        cc = unicodeGetCc(c);
        if (cc != ccReference) {
            printf("ERROR: c=%04x cc=%d cc_ref=%d\n",
                   c, cc, ccReference);
            exit(1);
        }
    }
#ifdef PROFILE
    {
        int64_t ti, count;

        ti = getTimeNanoseconds();
        count = 0;
        /* only do it on meaningful chars */
        for(c = 0x20; c <= 0xffff; c++) {
            ccReference = unicodeDb[c].combiningClass;
            cc = unicodeGetCc(c);
            count++;
        }
        ti = getTimeNanoseconds() - ti;
        printf("cc time=%0.1f ns/char\n",
               (double)ti / count);
    }
#endif
}

void normalizationTest(const char *filename)
{
    FILE *f;
    char line[4096], *p;
    int *inString, *nfcString, *nfdString, *nfkcString, *nfkdString;
    int inLength, nfcLength, nfdLength, nfkcLength, nfkdLength;
    int *buffer, bufferLength, position;

    f = fopen(filename, "rb");
    if (!f) {
        perror(filename);
        exit(1);
    }
    position = 0;
    for(;;) {
        if (!get_line(line, sizeof(line), f))
            break;
        position++;
        p = line;
        while (isspace(*p))
            p++;
        if (*p == '#' || *p == '@')
            continue;
        inString = getFieldString(&inLength, p, 0);
        nfcString = getFieldString(&nfcLength, p, 1);
        nfdString = getFieldString(&nfdLength, p, 2);
        nfkcString = getFieldString(&nfkcLength, p, 3);
        nfkdString = getFieldString(&nfkdLength, p, 4);

        //        dump_str("in", in_str, in_len);

        bufferLength = unicodeNormalize((uint32_t **)&buffer, (uint32_t *)inString, inLength, UNICODE_NFD, NULL, NULL);
        checkString("nfd", position, inString, inLength, buffer, bufferLength, nfdString, nfdLength);
        free(buffer);

        bufferLength = unicodeNormalize((uint32_t **)&buffer, (uint32_t *)inString, inLength, UNICODE_NFKD, NULL, NULL);
        checkString("nfkd", position, inString, inLength, buffer, bufferLength, nfkdString, nfkdLength);
        free(buffer);

        bufferLength = unicodeNormalize((uint32_t **)&buffer, (uint32_t *)inString, inLength, UNICODE_NFC, NULL, NULL);
        checkString("nfc", position, inString, inLength, buffer, bufferLength, nfcString, nfcLength);
        free(buffer);

        bufferLength = unicodeNormalize((uint32_t **)&buffer, (uint32_t *)inString, inLength, UNICODE_NFKC, NULL, NULL);
        checkString("nfkc", position, inString, inLength, buffer, bufferLength, nfkcString, nfkcLength);
        free(buffer);

        free(inString);
        free(nfcString);
        free(nfdString);
        free(nfkcString);
        free(nfkdString);
    }
    fclose(f);
}
#endif

int main(int argumentCount, char *argumentValues[])
{
    const char *unicodeDbPath, *outfilename;
    char filename[1024];
    int argument = 1;

    if (argument >= argumentCount || (!strcmp(argumentValues[argument], "-h") || !strcmp(argumentValues[argument], "--help"))) {
        printf("usage: %s PATH [OUTPUT]\n"
               "  PATH    path to the Unicode database directory\n"
               "  OUTPUT  name of the output file.  If omitted, a self test is performed\n"
               "          using the files from the Unicode library\n"
               , argumentValues[0]);
        return 1;
    }
    unicodeDbPath = argumentValues[argument++];
    outfilename = NULL;
    if (argument < argumentCount)
        outfilename = argumentValues[argument++];

    unicodeDb = mallocz(sizeof(unicodeDb[0]) * (CHARCODE_MAX + 1));
    reStringListInitialize(&rgiEmojiZwjSequence);
    dynamicBufferInitialize(&rgiEmojiTagSequence);

    snprintf(filename, sizeof(filename), "%s/UnicodeData.txt", unicodeDbPath);

    parseUnicodeData(filename);

    snprintf(filename, sizeof(filename), "%s/SpecialCasing.txt", unicodeDbPath);
    parseSpecialCasing(unicodeDb, filename);

    snprintf(filename, sizeof(filename), "%s/CaseFolding.txt", unicodeDbPath);
    parseCaseFolding(unicodeDb, filename);

    snprintf(filename, sizeof(filename), "%s/CompositionExclusions.txt", unicodeDbPath);
    parseCompositionExclusions(filename);

    snprintf(filename, sizeof(filename), "%s/DerivedCoreProperties.txt", unicodeDbPath);
    parseDerivedCoreProperties(filename);

    snprintf(filename, sizeof(filename), "%s/DerivedNormalizationProps.txt", unicodeDbPath);
    parseDerivedNormProperties(filename);

    snprintf(filename, sizeof(filename), "%s/PropList.txt", unicodeDbPath);
    parsePropertyList(filename);

    snprintf(filename, sizeof(filename), "%s/Scripts.txt", unicodeDbPath);
    parseScripts(filename);

    snprintf(filename, sizeof(filename), "%s/ScriptExtensions.txt",
             unicodeDbPath);
    parseScriptExtensions(filename);

    snprintf(filename, sizeof(filename), "%s/emoji-data.txt",
             unicodeDbPath);
    parsePropertyList(filename);

    snprintf(filename, sizeof(filename), "%s/emoji-sequences.txt",
             unicodeDbPath);
    parseSequencePropertyList(filename);

    snprintf(filename, sizeof(filename), "%s/emoji-zwj-sequences.txt",
             unicodeDbPath);
    parseSequencePropertyList(filename);

    //    dump_unicode_data(unicode_db);
    buildConvTable(unicodeDb);

#ifdef DUMP_CASE_FOLDING_SPECIAL_CASES
    dumpCaseFoldingSpecialCases(unicodeDb);
#endif

    if (!outfilename) {
#ifdef USE_TEST
        checkCaseConv();
        check_flags();
        checkDecomposeTable();
        checkComposeTable();
        checkCcTable();
        snprintf(filename, sizeof(filename), "%s/NormalizationTest.txt", unicodeDbPath);
        normalizationTest(filename);
#else
        fprintf(stderr, "Tests are not compiled\n");
        exit(1);
#endif
    } else
    {
        FILE *fo = fopen(outfilename, "wb");

        if (!fo) {
            perror(outfilename);
            exit(1);
        }
        fprintf(fo,
                "/* Compressed unicode tables */\n"
                "/* Automatically generated file - do not edit */\n"
                "\n"
                "#include <stdint.h>\n"
                "\n");
        dumpCaseConvTable(fo);
        computeInternalProperties();
        buildFlagsTables(fo);
        fprintf(fo, "#ifdef CONFIG_ALL_UNICODE\n\n");
        buildCcTable(fo);
        buildDecomposeTable(fo);
        buildGeneralCategoryTable(fo);
        buildScriptTable(fo);
        buildScriptExtensionTable(fo);
        buildPropertyListTable(fo);
        buildSequencePropertyListTable(fo);
        fprintf(fo, "#endif /* CONFIG_ALL_UNICODE */\n");
        fprintf(fo, "/* %u tables / %u bytes, %u index / %u bytes */\n",
                totalTables, totalTableBytes, totalIndex, totalIndexBytes);
        fclose(fo);
    }
    reStringListFree(&rgiEmojiZwjSequence);
    return 0;
}
