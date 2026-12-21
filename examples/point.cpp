/*
 * QuickJS: Example of C module with a class
 *
 * Copyright (c) 2019 Fabrice Bellard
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
#include "quickjs.h"
#define JS_HOST_BUILD
#include "internal.h"
#include <math.h>

#define countof(x) (sizeof(x) / sizeof((x)[0]))

/* Point Class */

typedef struct {
    int x;
    int y;
} JSPointData;

static JSClassID js_point_class_id;

static void js_point_finalizer(JSRuntime *rt, JSValue val)
{
    JSPointData *s = JS_GetOpaque(val, js_point_class_id);
    /* Note: 's' can be NULL in case JS_SetOpaque() was not called */
    rt->Free(s);
}

static JSValue js_point_ctor(JSContext *ctx,
                             JSValueConst new_target,
                             int argc, JSValueConst *argv)
{
    JSPointData *s;
    JSValue obj = JS_UNDEFINED;
    JSValue proto;

    s = js_mallocz(ctx, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;
    if (ctx->ToInt32(&s->x, argv[0]))
        goto fail;
    if (ctx->ToInt32(&s->y, argv[1]))
        goto fail;
    /* using new_target to get the prototype is necessary when the
       class is extended. */
    proto = ctx->GetPropertyStr(new_target, CSTR("prototype"));
    if (JS_IsException(proto))
        goto fail;
    obj = ctx->NewObjectProtoClass(proto, js_point_class_id);
    ctx->FreeValue(proto);
    if (JS_IsException(obj))
        goto fail;
    JS_SetOpaque(obj, s);
    return obj;
 fail:
    js_free(ctx, s);
    ctx->FreeValue(obj);
    return JS_EXCEPTION;
}

static JSValue js_point_get_xy(JSContext *ctx, JSValueConst this_val, int magic)
{
    JSPointData *s = ctx->GetOpaque2(this_val, js_point_class_id);
    if (!s)
        return JS_EXCEPTION;
    if (magic == 0)
        return ctx->NewInt32(s->x);
    else
        return ctx->NewInt32(s->y);
}

static JSValue js_point_set_xy(JSContext *ctx, JSValueConst this_val, JSValue val, int magic)
{
    JSPointData *s = ctx->GetOpaque2(this_val, js_point_class_id);
    int v;
    if (!s)
        return JS_EXCEPTION;
    if (ctx->ToInt32(&v, val))
        return JS_EXCEPTION;
    if (magic == 0)
        s->x = v;
    else
        s->y = v;
    return JS_UNDEFINED;
}

static JSValue js_point_norm(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    JSPointData *s = ctx->GetOpaque2(this_val, js_point_class_id);
    if (!s)
        return JS_EXCEPTION;
    return ctx->NewFloat64(sqrt((double)s->x * s->x + (double)s->y * s->y));
}

static JSClassDef js_point_class = {
    "Point",
    .finalizer = js_point_finalizer,
};

static const JSCFunctionListEntry js_point_proto_funcs[] = {
    JS_CGETSET_MAGIC_DEF("x", js_point_get_xy, js_point_set_xy, 0),
    JS_CGETSET_MAGIC_DEF("y", js_point_get_xy, js_point_set_xy, 1),
    JS_CFUNC_DEF("norm", 0, js_point_norm),
};

static int js_point_init(JSContext *ctx, JSModuleDef *m)
{
    JSValue point_proto, point_class;

    /* create the Point class */
    JS_NewClassID(&js_point_class_id);
    ctx->GetRuntime()->NewClass(js_point_class_id, &js_point_class);

    point_proto = ctx->NewObject();
    ctx->SetPropertyFunctionList(point_proto, js_point_proto_funcs, countof(js_point_proto_funcs));

    point_class = ctx->NewCFunction2(js_point_ctor, CSTR("Point"), 2, JS_CFUNC_constructor, 0);
    /* set proto.constructor and ctor.prototype */
    ctx->SetConstructor(point_class, point_proto);
    ctx->SetClassProto(js_point_class_id, point_proto);

    ctx->SetModuleExport(m, CSTR("Point"), point_class);
    return 0;
}

extern "C" JSModuleDef *js_init_module(JSContext *ctx, const char *module_name)
{
    JSModuleDef *m;
    m = ctx->NewCModule(CString::FromNul(module_name, CSTRING_MAX_LEN), js_point_init);
    if (!m)
        return NULL;
    ctx->AddModuleExport(m, CSTR("Point"));
    return m;
}
