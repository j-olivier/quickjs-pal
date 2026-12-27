/* mkseeds <outdir> file.js...: compile each file and write its serialized
   bytecode to <outdir>/<n>.bin, as seeds for the bytecode fuzzer */
#include <stdio.h>
#include <stdlib.h>
#include "quickjs.h"
#define JS_HOST_BUILD
#include "internal.h"

int main(int argumentCount, char **argumentValues)
{
    int i, n = 0;
    JSRuntime *runtime = JS_NewRuntime();
    JSContext *context = runtime->NewContext();
    for (i = 2; i < argumentCount; i++) {
        FILE *f = fopen(argumentValues[i], "rb");
        if (!f)
            continue;
        fseek(f, 0, SEEK_END);
        long length = ftell(f);
        fseek(f, 0, SEEK_SET);
        char *buffer = (char *)malloc(length + 1);
        if (fread(buffer, 1, length, f) != (size_t)length) {
            fclose(f);
            continue;
        }
        buffer[length] = 0;
        fclose(f);
        JSValue v = context->Eval(buffer, length, argumentValues[i], JS_EVAL_FLAG_COMPILE_ONLY);
        if (!JS_IsException(v)) {
            size_t size;
            uint8_t *out = context->WriteObject(&size, v, JS_WRITE_OBJ_BYTECODE);
            if (out) {
                char name[1024];
                snprintf(name, sizeof(name), "%s/%d.bin", argumentValues[1], n++);
                FILE *o = fopen(name, "wb");
                fwrite(out, 1, size, o);
                fclose(o);
                context->Free(out);
            }
        } else {
            /* the pending exception is replaced by the next failure and freed with the context */
        }
        context->FreeValue(v);
        free(buffer);
    }
    printf("%d seeds\n", n);
    JS_FreeContext(context);
    runtime->FreeRuntime();
    return 0;
}
