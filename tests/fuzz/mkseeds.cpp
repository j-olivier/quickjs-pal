/* mkseeds <outdir> file.js...: compile each file and write its serialized
   bytecode to <outdir>/<n>.bin, as seeds for the bytecode fuzzer */
#include <stdio.h>
#include <stdlib.h>
#include "quickjs.h"
#define JS_HOST_BUILD
#include "internal.h"

int main(int argc, char **argv)
{
    int i, n = 0;
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    for (i = 2; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        if (!f)
            continue;
        fseek(f, 0, SEEK_END);
        long len = ftell(f);
        fseek(f, 0, SEEK_SET);
        char *buf = (char *)malloc(len + 1);
        if (fread(buf, 1, len, f) != (size_t)len) {
            fclose(f);
            continue;
        }
        buf[len] = 0;
        fclose(f);
        JSValue v = JS_Eval(ctx, buf, len, argv[i], JS_EVAL_FLAG_COMPILE_ONLY);
        if (!JS_IsException(v)) {
            size_t size;
            uint8_t *out = JS_WriteObject(ctx, &size, v, JS_WRITE_OBJ_BYTECODE);
            if (out) {
                char name[1024];
                snprintf(name, sizeof(name), "%s/%d.bin", argv[1], n++);
                FILE *o = fopen(name, "wb");
                fwrite(out, 1, size, o);
                fclose(o);
                ctx->Free(out);
            }
        } else {
            /* the pending exception is replaced by the next failure and freed with the context */
        }
        ctx->FreeValue(v);
        free(buf);
    }
    printf("%d seeds\n", n);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}
