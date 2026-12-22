/*
 * QuickJS bytecode statistics
 *
 * Analyse the bytecode dumps produced by "qjs --bc-dump file" or
 * "run-test262 -B file" in order to find the opcode sequences which are
 * frequent enough to be worth merging into a single opcode.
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
#include <stdint.h>
#include <inttypes.h>
#include <string.h>

#include "../cutils.h"
#include "../bc_dump.h"

/* the opcode table is rebuilt here so that the dump can be analysed
   without any quickjs internal header. It must match the quickjs.c
   version which generated the dump: SHORT_OPCODES is 1 there. */
#define SHORT_OPCODES 1

typedef enum OPCodeFormat {
#define FMT(f) OP_FMT_ ## f,
#define DEF(id, size, n_pop, n_push, f)
#include "../quickjs-opcode.h"
#undef DEF
#undef FMT
} OPCodeFormat;

enum OPCodeEnum {
#define FMT(f)
#define DEF(id, size, n_pop, n_push, f) OP_ ## id,
#define def(id, size, n_pop, n_push, f)
#include "../quickjs-opcode.h"
#undef def
#undef DEF
#undef FMT
    OP_COUNT, /* excluding temporary opcodes */
    OP_TEMP_START = OP_nop + 1,
    OP___dummy = OP_TEMP_START - 1,
#define FMT(f)
#define DEF(id, size, n_pop, n_push, f)
#define def(id, size, n_pop, n_push, f) OP_ ## id,
#include "../quickjs-opcode.h"
#undef def
#undef DEF
#undef FMT
    OP_TEMP_END,
};

typedef struct {
    const char *name;
    uint8_t size;
    uint8_t n_pop;
    uint8_t n_push;
    uint8_t fmt;
} OpCode;

static const OpCode opcode_info[OP_COUNT + (OP_TEMP_END - OP_TEMP_START)] = {
#define FMT(f)
#define DEF(id, size, n_pop, n_push, f) { #id, size, n_pop, n_push, OP_FMT_ ## f },
#include "../quickjs-opcode.h"
#undef DEF
#undef FMT
};

#define short_opcode_info(op)           \
    opcode_info[(op) >= OP_TEMP_START ? \
                (op) + (OP_TEMP_END - OP_TEMP_START) : (op)]

#define MAX_SEQ_LEN 8 /* one opcode per byte of the hash table key */

enum {
    SORT_AUTO, /* by execution count if available, by occurrences otherwise */
    SORT_EXEC,
    SORT_COUNT,
    SORT_FUNCS,
};

/* ---------------------------------------------------------------------- */
/* sequence table: one open addressing hash table per sequence length */

typedef struct {
    uint64_t key;        /* the opcodes, one per byte */
    uint64_t count;      /* number of occurrences in the bytecode */
    uint64_t func_count; /* number of functions containing the sequence */
    uint64_t exec;       /* number of times the sequence was executed */
    uint32_t last_func;  /* last function id, to count func_count once */
    int used;
} SeqEntry;

typedef struct {
    SeqEntry *tab;
    size_t size; /* power of two */
    size_t count;
} SeqTable;

static SeqTable seq_tables[MAX_SEQ_LEN + 1];
static int max_seq_len = 4;
static int top_count = 20;
static uint64_t min_count = 2;
static int cross_blocks; /* if TRUE, ignore the basic block boundaries */
static int sort_key = SORT_AUTO;

static void *xmallocz(size_t size)
{
    void *ptr = calloc(1, size);
    if (!ptr) {
        fprintf(stderr, "bc_stats: out of memory\n");
        exit(1);
    }
    return ptr;
}

static uint64_t seq_hash(uint64_t key)
{
    /* splitmix64 finalizer */
    key += UINT64_C(0x9e3779b97f4a7c15);
    key = (key ^ (key >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    key = (key ^ (key >> 27)) * UINT64_C(0x94d049bb133111eb);
    return key ^ (key >> 31);
}

static void seq_table_resize(SeqTable *st)
{
    size_t new_size, i, j, mask;
    SeqEntry *new_tab;

    new_size = st->size ? st->size * 2 : 4096;
    new_tab = xmallocz(new_size * sizeof(*new_tab));
    mask = new_size - 1;
    for(i = 0; i < st->size; i++) {
        if (st->tab[i].used) {
            for(j = seq_hash(st->tab[i].key) & mask; new_tab[j].used;
                j = (j + 1) & mask)
                ;
            new_tab[j] = st->tab[i];
        }
    }
    free(st->tab);
    st->tab = new_tab;
    st->size = new_size;
}

/* return the entry of the sequence, creating it if needed */
static SeqEntry *seq_get(int len, uint64_t key)
{
    SeqTable *st = &seq_tables[len];
    size_t i, mask;

    if ((st->count + 1) > (st->size / 2))
        seq_table_resize(st);
    mask = st->size - 1;
    for(i = seq_hash(key) & mask; st->tab[i].used; i = (i + 1) & mask) {
        if (st->tab[i].key == key)
            return &st->tab[i];
    }
    st->count++;
    st->tab[i].used = TRUE;
    st->tab[i].key = key;
    st->tab[i].last_func = UINT32_MAX;
    return &st->tab[i];
}

/* the sequence was found at one more place in the bytecode of function
   'func_id' */
static void seq_add(int len, uint64_t key, uint32_t func_id)
{
    SeqEntry *e = seq_get(len, key);

    e->count++;
    if (e->last_func != func_id) {
        e->last_func = func_id;
        e->func_count++;
    }
}

/* the sequence was executed 'exec' more times */
static void seq_add_exec(int len, uint64_t key, uint64_t exec)
{
    seq_get(len, key)->exec += exec;
}

/* total size in bytes of the instructions of the sequence */
static uint32_t seq_bytes(int len, uint64_t key)
{
    uint32_t bytes;
    int i;

    bytes = 0;
    for(i = 0; i < len; i++)
        bytes += short_opcode_info((key >> (i * 8)) & 0xff).size;
    return bytes;
}

/* ---------------------------------------------------------------------- */
/* bytecode walking */

static uint64_t total_functions, total_bytes, total_insns;
static uint64_t total_invalid; /* opcodes not in the table */
static uint64_t total_exec; /* number of executed instructions */
static int has_profile; /* TRUE if the dump contains execution counts */
static uint64_t op_count_tab[OP_COUNT + (OP_TEMP_END - OP_TEMP_START)];
static uint64_t op_exec_tab[OP_COUNT + (OP_TEMP_END - OP_TEMP_START)];

static int op_index(int op)
{
    return (op >= OP_TEMP_START) ? op + (OP_TEMP_END - OP_TEMP_START) : op;
}

/* return TRUE if the next instruction is not reached by falling through
   the instruction 'op' */
static int op_is_unconditional_jump(int op)
{
    switch(op) {
    case OP_goto:
    case OP_goto8:
    case OP_goto16:
    case OP_inc_loc_goto8:
    case OP_gosub:
    case OP_ret:
    case OP_return:
    case OP_return_undef:
    case OP_return_async:
    case OP_throw:
    case OP_throw_error:
        return TRUE;
    default:
        return FALSE;
    }
}

/* Mark in 'bits' the instructions which cannot be merged with the
   previous one: the jump targets (a jump would land in the middle of the
   merged opcode) and the instructions which do not follow their
   predecessor in the execution (after an unconditional jump or a
   return). A conditional jump does not stop a sequence: the merged
   opcode would simply branch instead of executing its remaining part.
   Same decoding as dump_byte_code() in quickjs.c. */
static void find_block_starts(const uint8_t *tab, int len, uint8_t *bits)
{
    int pos, pos_next, op, addr;
    const OpCode *oi;

    for(pos = 0; pos < len; pos = pos_next) {
        op = tab[pos];
        if (op >= OP_COUNT)
            return; /* corrupted: give up, the caller reports it */
        oi = &short_opcode_info(op);
        pos_next = pos + oi->size;
        if (pos_next > len)
            return;
        addr = -1;
        switch(oi->fmt) {
        case OP_FMT_label8:
            addr = (int8_t)tab[pos + 1] + pos + 1;
            break;
        case OP_FMT_label16:
            addr = (int16_t)get_u16(tab + pos + 1) + pos + 1;
            break;
        case OP_FMT_loc8_label8:
            addr = (int8_t)tab[pos + 2] + pos + 2;
            break;
        case OP_FMT_atom_label_u8:
        case OP_FMT_atom_label_u16:
            addr = (int)get_u32(tab + pos + 5) + pos + 5;
            break;
        case OP_FMT_label:
        case OP_FMT_label_u16:
            addr = (int)get_u32(tab + pos + 1) + pos + 1;
            break;
        default:
            break;
        }
        if (addr >= 0 && addr < len)
            bits[addr] = TRUE;
        if (op_is_unconditional_jump(op) && pos_next < len)
            bits[pos_next] = TRUE;
    }
}

static void analyse_function(const uint8_t *bc_buf, int bc_len,
                             uint32_t func_id, const char *filename,
                             const char *func_name)
{
    uint8_t *block_starts;
    int pos, op, i, n, len;
    /* the opcodes of the instructions of the current basic block, in a
       circular buffer of the last MAX_SEQ_LEN ones */
    uint8_t ops[MAX_SEQ_LEN];
    int nb_ops; /* number of instructions since the start of the block */
    uint64_t key;

    total_functions++;
    total_bytes += bc_len;

    block_starts = xmallocz(bc_len + 1);
    if (!cross_blocks)
        find_block_starts(bc_buf, bc_len, block_starts);

    nb_ops = 0;
    for(pos = 0; pos < bc_len; pos += len) {
        op = bc_buf[pos];
        if (op >= OP_COUNT) {
            fprintf(stderr, "bc_stats: invalid opcode %d at %d in %s:%s "
                    "(dump generated by another quickjs version?)\n",
                    op, pos, filename, func_name);
            total_invalid++;
            break;
        }
        len = short_opcode_info(op).size;
        if (pos + len > bc_len) {
            fprintf(stderr, "bc_stats: truncated opcode %s at %d in %s:%s\n",
                    short_opcode_info(op).name, pos, filename, func_name);
            total_invalid++;
            break;
        }
        total_insns++;
        op_count_tab[op_index(op)]++;

        if (block_starts[pos])
            nb_ops = 0; /* a new basic block starts here */

        /* shift the window */
        for(i = MAX_SEQ_LEN - 1; i > 0; i--)
            ops[i] = ops[i - 1];
        ops[0] = op;
        nb_ops++;

        /* count all the sequences ending on the current instruction.
           ops[i] is the i-th instruction before the current one, and it
           is stored in the byte i of the key, so that the first opcode of
           the sequence is in the most significant byte. */
        n = min_int(nb_ops, min_int(max_seq_len, MAX_SEQ_LEN));
        key = ops[0];
        for(i = 1; i < n; i++) {
            key |= (uint64_t)ops[i] << (i * 8);
            seq_add(i + 1, key, func_id);
        }
    }
    free(block_starts);
}

/* an executed opcode sequence, as reported by JS_EnumBytecodeProfile():
   'ops' is in execution order */
static void add_exec_seq(const uint8_t *ops, int nb_ops, uint64_t count,
                         const char *filename)
{
    uint64_t key;
    int i;

    has_profile = TRUE;
    if (nb_ops == 1) {
        if (ops[0] >= OP_COUNT) {
            fprintf(stderr, "%s: invalid opcode %d in the profile\n",
                    filename, ops[0]);
            total_invalid++;
            return;
        }
        total_exec += count;
        op_exec_tab[op_index(ops[0])] += count;
        return;
    }
    if (nb_ops > MAX_SEQ_LEN)
        return; /* cannot be represented: ignore */
    key = 0;
    for(i = 0; i < nb_ops; i++) {
        if (ops[i] >= OP_COUNT) {
            fprintf(stderr, "%s: invalid opcode %d in the profile\n",
                    filename, ops[i]);
            total_invalid++;
            return;
        }
        /* the first executed opcode is in the most significant byte */
        key |= (uint64_t)ops[i] << ((nb_ops - 1 - i) * 8);
    }
    if (nb_ops <= max_seq_len)
        seq_add_exec(nb_ops, key, count);
}

/* ---------------------------------------------------------------------- */
/* dump file reading */

static void read_error(const char *filename)
{
    fprintf(stderr, "%s: truncated or corrupted dump\n", filename);
    exit(1);
}

static void read_dump(const char *filename)
{
    FILE *f;
    uint8_t hdr[12], magic[BC_DUMP_MAGIC_LEN], ops[256];
    uint32_t bc_len, filename_len, func_name_len, buf_size;
    uint8_t *buf;
    char name_buf[1024], func_buf[256];
    uint32_t func_id;
    int c, nb_ops;

    f = fopen(filename, "rb");
    if (!f) {
        perror(filename);
        exit(1);
    }
    if (fread(magic, 1, sizeof(magic), f) != sizeof(magic) ||
        memcmp(magic, BC_DUMP_MAGIC, sizeof(magic)) != 0) {
        fprintf(stderr, "%s: not a quickjs bytecode dump (or generated by "
                "another version)\n", filename);
        exit(1);
    }
    buf = NULL;
    buf_size = 0;
    func_id = 0;
    for(;;) {
        c = fgetc(f);
        if (c < 0)
            break; /* end of file */
        switch(c) {
        case BC_DUMP_TAG_FUNC:
            if (fread(hdr, 1, 12, f) != 12)
                read_error(filename);
            bc_len = bc_dump_get_u32(hdr);
            filename_len = bc_dump_get_u32(hdr + 4);
            func_name_len = bc_dump_get_u32(hdr + 8);
            if (bc_len > buf_size) {
                buf_size = bc_len;
                buf = realloc(buf, buf_size);
                if (!buf) {
                    fprintf(stderr, "bc_stats: out of memory\n");
                    exit(1);
                }
            }
            /* the names are only used for the error messages */
            if (filename_len >= sizeof(name_buf) ||
                func_name_len >= sizeof(func_buf) ||
                fread(name_buf, 1, filename_len, f) != filename_len ||
                fread(func_buf, 1, func_name_len, f) != func_name_len ||
                fread(buf, 1, bc_len, f) != bc_len)
                read_error(filename);
            name_buf[filename_len] = '\0';
            func_buf[func_name_len] = '\0';
            analyse_function(buf, bc_len, func_id, name_buf, func_buf);
            func_id++;
            break;
        case BC_DUMP_TAG_SEQ:
            nb_ops = fgetc(f);
            if (nb_ops <= 0)
                read_error(filename);
            if (fread(ops, 1, nb_ops, f) != (size_t)nb_ops ||
                fread(hdr, 1, 8, f) != 8)
                read_error(filename);
            add_exec_seq(ops, nb_ops, bc_dump_get_u64(hdr), filename);
            break;
        default:
            fprintf(stderr, "%s: unknown record type %d\n", filename, c);
            exit(1);
        }
    }
    free(buf);
    fclose(f);
}

/* ---------------------------------------------------------------------- */
/* report */

static int seq_cmp(const void *a, const void *b)
{
    const SeqEntry *e1 = a, *e2 = b;
    int key;

    key = sort_key;
    if (key == SORT_AUTO)
        key = has_profile ? SORT_EXEC : SORT_COUNT;
    if (key == SORT_EXEC && e1->exec != e2->exec)
        return e2->exec > e1->exec ? 1 : -1;
    /* sorting by the number of functions containing the sequence avoids
       giving too much weight to a single large generated test */
    if (key == SORT_FUNCS && e1->func_count != e2->func_count)
        return e2->func_count > e1->func_count ? 1 : -1;
    if (e1->count != e2->count)
        return e2->count > e1->count ? 1 : -1;
    /* stable enough for a report: order by key */
    return e2->key > e1->key ? 1 : (e2->key < e1->key ? -1 : 0);
}

static void print_seq_key(int len, uint64_t key)
{
    int i, op;

    for(i = len - 1; i >= 0; i--) {
        op = (key >> (i * 8)) & 0xff;
        printf("%s%s", short_opcode_info(op).name, i != 0 ? " " : "");
    }
}

static void print_sequences(int len)
{
    SeqTable *st = &seq_tables[len];
    SeqEntry *tab;
    size_t i, n;
    int k;

    tab = xmallocz(sizeof(*tab) * (st->count + 1));
    n = 0;
    for(i = 0; i < st->size; i++) {
        if (st->tab[i].used &&
            (st->tab[i].count >= min_count || st->tab[i].exec >= min_count))
            tab[n++] = st->tab[i];
    }
    qsort(tab, n, sizeof(*tab), seq_cmp);

    printf("\n%d opcode sequences (%zu distinct, %zu selected):\n\n",
           len, st->count, n);
    if (has_profile) {
        printf("%14s %7s %10s %8s %6s  %s\n",
               "EXEC", "SAVED", "COUNT", "FUNCS", "BYTES", "SEQUENCE");
    } else {
        printf("%10s %10s %6s %8s  %s\n",
               "COUNT", "FUNCS", "BYTES", "SAVED", "SEQUENCE");
    }
    for(k = 0; k < top_count && (size_t)k < n; k++) {
        if (has_profile) {
            printf("%14"PRIu64" %6.2f%% %10"PRIu64" %8"PRIu64" %6u  ",
                   tab[k].exec,
                   total_exec ? 100.0 * tab[k].exec * (len - 1) / total_exec : 0,
                   tab[k].count, tab[k].func_count,
                   seq_bytes(len, tab[k].key));
        } else {
            printf("%10"PRIu64" %10"PRIu64" %6u %8"PRIu64"  ",
                   tab[k].count, tab[k].func_count,
                   seq_bytes(len, tab[k].key), tab[k].count * (len - 1));
        }
        print_seq_key(len, tab[k].key);
        printf("\n");
    }
    free(tab);
}

typedef struct {
    const char *name;
    uint64_t count;
    uint64_t exec;
} OpStat;

static int op_stat_cmp(const void *a, const void *b)
{
    const OpStat *e1 = a, *e2 = b;

    if (has_profile && e1->exec != e2->exec)
        return e2->exec > e1->exec ? 1 : -1;
    if (e1->count != e2->count)
        return e2->count > e1->count ? 1 : -1;
    return strcmp(e1->name, e2->name);
}

static void print_opcodes(void)
{
    OpStat *tab;
    size_t n;
    int op, k;

    n = countof(op_count_tab);
    tab = xmallocz(sizeof(*tab) * n);
    for(op = 0; (size_t)op < n; op++) {
        tab[op].name = opcode_info[op].name;
        tab[op].count = op_count_tab[op];
        tab[op].exec = op_exec_tab[op];
    }
    qsort(tab, n, sizeof(*tab), op_stat_cmp);

    printf("\nmost frequent opcodes:\n\n");
    if (has_profile) {
        printf("%14s %7s %10s %7s  %s\n",
               "EXEC", "EXEC%", "COUNT", "SHARE", "OPCODE");
    } else {
        printf("%10s %7s  %s\n", "COUNT", "SHARE", "OPCODE");
    }
    for(k = 0; k < top_count && (size_t)k < n; k++) {
        if (tab[k].count == 0 && tab[k].exec == 0)
            break;
        if (has_profile) {
            printf("%14"PRIu64" %6.2f%% %10"PRIu64" %6.2f%%  %s\n",
                   tab[k].exec,
                   total_exec ? 100.0 * tab[k].exec / total_exec : 0,
                   tab[k].count,
                   total_insns ? 100.0 * tab[k].count / total_insns : 0,
                   tab[k].name);
        } else {
            printf("%10"PRIu64" %6.2f%%  %s\n", tab[k].count,
                   100.0 * tab[k].count / total_insns, tab[k].name);
        }
    }
    free(tab);
}

static void help(void)
{
    printf("usage: bc_stats [options] dumpfile...\n"
           "\n"
           "Report the most frequent opcode sequences of the bytecode dumps\n"
           "generated by 'qjs --bc-dump dumpfile' or by 'run-test262 -B\n"
           "dumpfile'. Only the sequences which could be merged into a single\n"
           "opcode are counted: the instructions must be contiguous and none\n"
           "of them, except the first one, may be a jump target.\n"
           "\n"
           "options:\n"
           "-n length      maximum sequence length (default=%d, max=%d)\n"
           "-k count       number of sequences displayed (default=%d)\n"
           "-c count       ignore the sequences seen less than 'count' times"
           " (default=%"PRIu64")\n"
           "-a             also count the sequences crossing the basic block"
           " boundaries\n"
           "-E             sort by execution count (default if the dump"
           " contains a profile)\n"
           "-C             sort by number of occurrences in the bytecode\n"
           "-F             sort by the number of functions containing the"
           " sequence\n",
           max_seq_len, MAX_SEQ_LEN, top_count, min_count);
    exit(1);
}

int main(int argc, char **argv)
{
    int i, len;

    for(i = 1; i < argc && argv[i][0] == '-'; i++) {
        const char *opt = argv[i];
        if (!strcmp(opt, "-a")) {
            cross_blocks = TRUE;
        } else if (!strcmp(opt, "-E")) {
            sort_key = SORT_EXEC;
        } else if (!strcmp(opt, "-C")) {
            sort_key = SORT_COUNT;
        } else if (!strcmp(opt, "-F")) {
            sort_key = SORT_FUNCS;
        } else if (!strcmp(opt, "-n") && i + 1 < argc) {
            max_seq_len = atoi(argv[++i]);
            if (max_seq_len < 2 || max_seq_len > MAX_SEQ_LEN)
                help();
        } else if (!strcmp(opt, "-k") && i + 1 < argc) {
            top_count = atoi(argv[++i]);
        } else if (!strcmp(opt, "-c") && i + 1 < argc) {
            min_count = strtoull(argv[++i], NULL, 0);
        } else {
            help();
        }
    }
    if (i >= argc)
        help();
    for(; i < argc; i++)
        read_dump(argv[i]);

    printf("%"PRIu64" functions, %"PRIu64" bytes of bytecode, "
           "%"PRIu64" instructions\n",
           total_functions, total_bytes, total_insns);
    if (total_invalid != 0) {
        printf("%"PRIu64" functions could not be fully decoded\n",
               total_invalid);
    }
    if (has_profile) {
        printf("%"PRIu64" executed instructions\n", total_exec);
    }
    if (total_insns == 0 && total_exec == 0)
        return 0;
    if (total_functions != 0) {
        printf("average function size: %.1f bytes, %.1f instructions\n",
               (double)total_bytes / total_functions,
               (double)total_insns / total_functions);
    }
    print_opcodes();
    for(len = 2; len <= max_seq_len; len++)
        print_sequences(len);
    if (has_profile) {
        printf("\nEXEC  = number of times the sequence was executed as a "
               "sequence\n"
               "SAVED = share of the executed instructions (hence of the "
               "dispatches) which\n"
               "        would be removed by merging the sequence into a "
               "single opcode\n"
               "COUNT = number of occurrences in the bytecode, FUNCS = in "
               "how many functions\n"
               "BYTES = size in bytes of the sequence\n"
               "\n"
               "COUNT = 0 means that the sequence was executed but that the "
               "merged opcode\n"
               "could not be used: one of its instructions, except the "
               "first one, is a jump\n"
               "target, so a jump would land in the middle of the merged "
               "opcode.\n");
    } else {
        printf("\nSAVED = opcode bytes removed if the sequence is merged "
               "into a\nsingle opcode (one dispatch is also saved per "
               "removed opcode).\n");
    }
    return 0;
}
