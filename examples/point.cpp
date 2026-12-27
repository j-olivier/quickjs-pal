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

static JSClassID jsPointClassId;

static void jsPointFinalizer(JSRuntime *runtime, JSValue value)
{
    JSPointData *s = JS_GetOpaque(value, jsPointClassId);
    /* Note: 's' can be NULL in case JS_SetOpaque() was not called */
    runtime->Free(s);
}

static JSValue jsPointConstructor(JSContext *context,
                             JSValueConst new_target,
                             int argumentCount, JSValueConst *argumentValues)
{
    JSPointData *s;
    JSValue object = JS_UNDEFINED;
    JSValue prototype;

    s = jsMallocz(context, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;
    if (context->ToInt32(&s->x, argumentValues[0]))
        goto fail;
    if (context->ToInt32(&s->y, argumentValues[1]))
        goto fail;
    /* using new_target to get the prototype is necessary when the
       class is extended. */
    prototype = context->GetPropertyStr(new_target, CSTR("prototype"));
    if (JS_IsException(prototype))
        goto fail;
    object = context->NewObjectProtoClass(prototype, jsPointClassId);
    context->FreeValue(prototype);
    if (JS_IsException(object))
        goto fail;
    JS_SetOpaque(object, s);
    return object;
 fail:
    jsFree(context, s);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue jsPointGetXy(JSContext *context, JSValueConst thisValue, int magic)
{
    JSPointData *s = context->GetOpaque2(thisValue, jsPointClassId);
    if (!s)
        return JS_EXCEPTION;
    if (magic == 0)
        return context->NewInt32(s->x);
    else
        return context->NewInt32(s->y);
}

static JSValue jsPointSetXy(JSContext *context, JSValueConst thisValue, JSValue value, int magic)
{
    JSPointData *s = context->GetOpaque2(thisValue, jsPointClassId);
    int v;
    if (!s)
        return JS_EXCEPTION;
    if (context->ToInt32(&v, value))
        return JS_EXCEPTION;
    if (magic == 0)
        s->x = v;
    else
        s->y = v;
    return JS_UNDEFINED;
}

static JSValue jsPointNorm(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    JSPointData *s = context->GetOpaque2(thisValue, jsPointClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewFloat64(sqrt((double)s->x * s->x + (double)s->y * s->y));
}

static JSClassDef jsPointClass = {
    "Point",
    .finalizer = jsPointFinalizer,
};

static const JSCFunctionListEntry jsPointPrototypeFunctions[] = {
    JS_CGETSET_MAGIC_DEF("x", jsPointGetXy, jsPointSetXy, 0),
    JS_CGETSET_MAGIC_DEF("y", jsPointGetXy, jsPointSetXy, 1),
    JS_CFUNC_DEF("norm", 0, jsPointNorm),
};

static int jsPointInitialize(JSContext *context, JSModuleDef *m)
{
    JSValue pointPrototype, pointClass;

    /* create the Point class */
    JS_NewClassID(&jsPointClassId);
    context->GetRuntime()->NewClass(jsPointClassId, &jsPointClass);

    pointPrototype = context->NewObject();
    context->SetPropertyFunctionList(pointPrototype, jsPointPrototypeFunctions, countof(jsPointPrototypeFunctions));

    pointClass = context->NewCFunction2(jsPointConstructor, CSTR("Point"), 2, JS_CFUNC_constructor, 0);
    /* set proto.constructor and ctor.prototype */
    context->SetConstructor(pointClass, pointPrototype);
    context->SetClassProto(jsPointClassId, pointPrototype);

    context->SetModuleExport(m, CSTR("Point"), pointClass);
    return 0;
}

extern "C" JSModuleDef *jsInitializeModule(JSContext *context, const char *module_name)
{
    JSModuleDef *m;
    m = context->NewCModule(CString::FromNul(module_name, CSTRING_MAX_LEN), jsPointInitialize);
    if (!m)
        return NULL;
    context->AddModuleExport(m, CSTR("Point"));
    return m;
}
