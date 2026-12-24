/*
 * Tests for the stack bytecode to register IR conversion.
 *
 * Compiles JavaScript with the engine, converts every function, encodes the
 * result and runs it through the load-time verifier. With file arguments the
 * files are compiled too, and the unsupported opcodes are tallied.
 *
 *   test_stack2reg [-v] [file.js ...]
 */
#define JS_HOST_BUILD 1
#include "internal.h"
#include "compiler/stack2reg.h"
#include "vm/regverify.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static bool verbose;
static const char *seed_dir; /* -seed <dir>: write fuzz seeds */
static unsigned seed_count;

struct Stats {
    unsigned funcs, converted, failed, verify_bad;
    uint32_t *unsupported;
    char *capture;      /* receives the dump of the first inner function */
    size_t capture_size;
    bool captured;
};

static void convert_function(JSContext *ctx, JSFunctionBytecode *b, Stats *st, const char *dump_name)
{
    st->funcs++;
    uint32_t nref = (uint32_t)b->closure_var_count;
    uint32_t *atoms = (uint32_t *)calloc(nref ? nref : 1, sizeof(uint32_t));
    for (uint32_t i = 0; i < nref; i++)
        atoms[i] = b->closure_var[i].var_name;

    S2RInput in;
    memset(&in, 0, sizeof(in));
    in.code = b->byte_code_buf;
    in.len = (size_t)b->byte_code_len;
    in.nargs = b->arg_count;
    in.nlocals = b->var_count;
    in.var_ref_atoms = atoms;
    in.nvar_refs = nref;
    in.atom_length = JS_ATOM_length;

    s2r_scan_unsupported(in.code, in.len, st->unsupported);
    if (seed_dir && in.nargs < 8 && in.nlocals < 8 && nref < 6 && in.len <= 4096 && seed_count < 400) {
        char path[512];
        snprintf(path, sizeof(path), "%s/s2r%u.bin", seed_dir, seed_count++);
        FILE *fp = fopen(path, "wb");
        if (fp) {
            fputc((int)in.nargs, fp); fputc((int)in.nlocals, fp); fputc((int)nref, fp);
            fwrite(in.code, 1, in.len, fp);
            fclose(fp);
        }
    }

    IRFunc f;
    f.init(ir_default_allocator);
    S2RResult res;
    bool ok = stack2reg(in, &f, &res);
    if (!ok) {
        st->failed++;
        if (verbose) {
            const char *name = "?";
            if (res.op >= 0)
                s2r_op_info((unsigned)res.op, &name, NULL, NULL, NULL);
            printf("  not converted: %s (%s at pc %u)\n", res.error, name, res.pc);
        }
    } else {
        uint32_t *words = NULL, nwords = 0;
        if (!f.encode(&words, &nwords)) {
            printf("FAIL encode: %s\n", f.error);
            failures++;
        } else {
            ConstKind *kinds = (ConstKind *)calloc(f.nconsts ? f.nconsts : 1, sizeof(ConstKind));
            for (uint32_t i = 0; i < f.nconsts; i++)
                kinds[i] = f.consts[i].kind;
            RegFuncDesc d;
            memset(&d, 0, sizeof(d));
            d.code = words;
            d.ncode = nwords;
            d.reg_types = f.reg_types;
            d.nregs = f.nregs;
            d.const_kinds = kinds;
            d.nconsts = f.nconsts;
            d.nparams = res.nparams;
            RegVerifyResult vr = reg_verify(d, ir_default_allocator);
            if (!vr.ok()) {
                st->verify_bad++;
                printf("FAIL verify: %s at word %u\n", reg_verify_error_name(vr.error), (unsigned)vr.pc);
                failures++;
            } else {
                st->converted++;
            }
            if (st->capture && dump_name && !st->captured && strcmp(dump_name, "inner") == 0) {
                st->captured = true;
                size_t used = 0;
                st->capture[0] = 0;
                for (uint32_t i = 0; i < f.ninsts; i++) {
                    char buf[160];
                    ir_dump_inst(f, i, buf, sizeof(buf));
                    used += (size_t)snprintf(st->capture + used, st->capture_size - used, "%s\n", buf);
                }
            }
            if (verbose && dump_name) {
                printf("  %s: %u insts, %u words, %u regs\n", dump_name, f.ninsts, nwords, f.nregs);
                for (uint32_t i = 0; i < f.ninsts; i++) {
                    char buf[160];
                    ir_dump_inst(f, i, buf, sizeof(buf));
                    printf("    %3u  %s\n", i, buf);
                }
            }
            free(kinds);
            ir_free_words(ir_default_allocator, words);
        }
    }
    f.destroy();
    free(atoms);
}

static void walk(JSContext *ctx, JSFunctionBytecode *b, Stats *st, const char *name)
{
    convert_function(ctx, b, st, name);
    for (int i = 0; i < b->cpool_count; i++) {
        JSValue v = b->cpool[i];
        if (JS_VALUE_GET_TAG(v) == JS_TAG_FUNCTION_BYTECODE)
            walk(ctx, (JSFunctionBytecode *)JS_VALUE_GET_PTR(v), st, name ? "inner" : NULL);
    }
}

static bool compile_and_convert(JSContext *ctx, const char *src, size_t len,
                                const char *filename, Stats *st, bool dump)
{
    JSValue v = ctx->Eval(src, len, filename, JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_VALUE_GET_TAG(v) != JS_TAG_FUNCTION_BYTECODE) {
        ctx->FreeValue(v);
        return false;
    }
    walk(ctx, (JSFunctionBytecode *)JS_VALUE_GET_PTR(v), st, dump ? filename : NULL);
    ctx->FreeValue(v);
    return true;
}

static void check_opcode_table(void)
{
    /* the converter numbers its opcodes like the engine */
    unsigned n = 0;
#define FMT(f)
#define def(id, size, n_pop, n_push, f)
#define DEF(id, size_, n_pop_, n_push_, f)                                    \
    {                                                                         \
        const char *name; unsigned size, np, nu;                              \
        CHECK(s2r_op_info(OP_ ## id, &name, &size, &np, &nu));                \
        CHECK(strcmp(name, #id) == 0);                                        \
        CHECK(size == size_ && np == n_pop_ && nu == n_push_);                \
        n++;                                                                  \
    }
#include "vm/quickjs-opcode.h"
#undef def
#undef DEF
#undef FMT
    CHECK(n == s2r_op_count());
    CHECK(n == (unsigned)OP_COUNT);
}

static char *read_file(const char *path, size_t *plen)
{
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return NULL;
    fseek(fp, 0, SEEK_END);
    long n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    char *buf = (char *)malloc((size_t)n + 1);
    size_t got = fread(buf, 1, (size_t)n, fp);
    fclose(fp);
    buf[got] = 0;
    *plen = got;
    return buf;
}

static void golden(JSContext *ctx, const char *src, const char *expected)
{
    Stats st;
    memset(&st, 0, sizeof(st));
    st.unsupported = (uint32_t *)calloc(s2r_op_count(), sizeof(uint32_t));
    char buf[4096];
    st.capture = buf;
    st.capture_size = sizeof(buf);
    buf[0] = 0;
    CHECK(compile_and_convert(ctx, src, strlen(src), "<golden>", &st, true));
    if (strcmp(buf, expected) != 0) {
        printf("FAIL golden: %s\n--- got\n%s--- expected\n%s", src, buf, expected);
        failures++;
    }
    free(st.unsupported);
}

static const char *snippets[] = {
    "function add(a, b) { return a + b; }",
    "function sum(n) { var s = 0; for (var i = 0; i < n; i++) s += i; return s; }",
    "function fib(n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }",
    "function obj(o) { o.x = o.y + 1; return o.x; }",
    "function arr(a, i) { a[i] = a[i + 1] * 2; return a.length; }",
    "function meth(o) { return o.f(1, 2, 3); }",
    "function strs(a) { return typeof a === 'string' ? '' : 'x' + a; }",
    "function logic(a, b) { if (a && !b) return 1; return a || b; }",
    "function mk() { return { a: 1, b: [1, 2] }; }",
    "function loop(n) { var t = 0; while (n > 0) { t = t + n; n = n - 1; } return t; }",
};

int main(int argc, char **argv)
{
    check_opcode_table();

    JSRuntime *rt = JS_NewRuntime();
    rt->direct = 0; /* this test exercises the conversion of stack code */
    JSContext *ctx = rt->NewContext();
    Stats st;
    memset(&st, 0, sizeof(st));
    st.unsupported = (uint32_t *)calloc(s2r_op_count(), sizeof(uint32_t));

    int first_file = 1;
    while (first_file < argc) {
        if (strcmp(argv[first_file], "-v") == 0) {
            verbose = true;
            first_file++;
        } else if (strcmp(argv[first_file], "-seed") == 0 && first_file + 1 < argc) {
            seed_dir = argv[first_file + 1];
            first_file += 2;
        } else {
            break;
        }
    }

    for (size_t i = 0; i < sizeof(snippets) / sizeof(snippets[0]); i++) {
        CHECK(compile_and_convert(ctx, snippets[i], strlen(snippets[i]), "<snippet>", &st, verbose));
        if (verbose) {
            printf("%s\n", snippets[i]);
        }
    }
    golden(ctx, "function add(a, b) { return a + b; }",
           "mov_any v2, v0\n"
           "mov_any v3, v1\n"
           "add_any v2, v2, v3\n"
           "ret_any v2\n");
    golden(ctx, "function g(o) { o.x = o.y + 1; return o.x; }",
           "mov_any v1, v0\n"
           "mov_any v2, v0\n"
           "getf_any v2, v2, k0\n"
           "ldk_any v3, k1\n"
           "add_any v2, v2, v3\n"
           "setf_any v1, v2, k2\n"
           "mov_any v1, v0\n"
           "getf_any v1, v1, k2\n"
           "ret_any v1\n");
    /* compare fused with the branch, loop back edge */
    golden(ctx, "function lp(n) { var t = 0; while (n > 0) { t = t + n; n = n - 1; } return t; }",
           "ldk_any v2, k0\n"
           "take_any v1, v2\n"
           "mov_any v2, v0\n"
           "ldk_any v3, k0\n"
           "gt_any v4, v2, v3\n"
           "jfalse_boolean v4, L0\n"
           "mov_any v2, v0\n"
           "add_any v1, v1, v2\n"
           "mov_any v2, v0\n"
           "ldk_any v3, k1\n"
           "sub_any v2, v2, v3\n"
           "take_any v0, v2\n"
           "jmp L1\n"
           "mov_any v2, v1\n"
           "ret_any v2\n");
    printf("snippets: %u functions, %u converted, %u not supported yet\n",
           st.funcs, st.converted, st.failed);
    CHECK(st.verify_bad == 0);

    if (argc > first_file) {
        Stats fs;
        memset(&fs, 0, sizeof(fs));
        fs.unsupported = (uint32_t *)calloc(s2r_op_count(), sizeof(uint32_t));
        for (int a = first_file; a < argc; a++) {
            size_t len;
            char *src = read_file(argv[a], &len);
            if (!src) {
                printf("cannot read %s\n", argv[a]);
                continue;
            }
            if (!compile_and_convert(ctx, src, len, argv[a], &fs, false))
                printf("%s: does not compile as a script\n", argv[a]);
            free(src);
        }
        printf("files: %u functions, %u converted, %u not supported yet, %u rejected by the verifier\n",
               fs.funcs, fs.converted, fs.failed, fs.verify_bad);
        CHECK(fs.verify_bad == 0);
        /* most frequent unsupported opcodes first */
        for (int rank = 0; rank < 25; rank++) {
            unsigned best = 0;
            for (unsigned op = 1; op < s2r_op_count(); op++)
                if (fs.unsupported[op] > fs.unsupported[best])
                    best = op;
            if (fs.unsupported[best] == 0)
                break;
            const char *name;
            s2r_op_info(best, &name, NULL, NULL, NULL);
            printf("  %-24s %u\n", name, fs.unsupported[best]);
            fs.unsupported[best] = 0;
        }
        free(fs.unsupported);
    }

    free(st.unsupported);
    JS_FreeContext(ctx);
    rt->FreeRuntime();
    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("stack2reg OK\n");
    return 0;
}
