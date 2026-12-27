/*
 * QuickJS Javascript Engine
 *
 * Function class
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* Function class */

JSValue jsFunctionPrototype(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    return JS_UNDEFINED;
}

/* XXX: add a specific eval mode so that Function("}), ({") is rejected */
JSValue jsFunctionConstructor(JSContext *context, JSValueConst new_target,
                                       int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSFunctionKindEnum functionKind = (JSFunctionKindEnum)magic;
    int i, n, returnValue;
    JSValue s, prototype, object = JS_UNDEFINED;
    StringBuffer bS, *b = &bS;

    stringBufferInitialize(context, b, 0);
    stringBufferPutc8(b, '(');

    if (functionKind == JS_FUNC_ASYNC || functionKind == JS_FUNC_ASYNC_GENERATOR) {
        stringBufferPuts8(b, CSTR("async "));
    }
    stringBufferPuts8(b, CSTR("function"));

    if (functionKind == JS_FUNC_GENERATOR || functionKind == JS_FUNC_ASYNC_GENERATOR) {
        stringBufferPutc8(b, '*');
    }
    stringBufferPuts8(b, CSTR(" anonymous("));

    n = argumentCount - 1;
    for(i = 0; i < n; i++) {
        if (i != 0) {
            stringBufferPutc8(b, ',');
        }
        if (stringBufferConcatValue(b, argumentValues[i]))
            goto fail;
    }
    stringBufferPuts8(b, CSTR("\n) {\n"));
    if (n >= 0) {
        if (stringBufferConcatValue(b, argumentValues[n]))
            goto fail;
    }
    stringBufferPuts8(b, CSTR("\n})"));
    s = stringBufferEnd(b);
    if (JS_IsException(s))
        goto fail1;

    object = JS_EvalObject(context, context->globalObject, s, JS_EVAL_TYPE_INDIRECT, -1);
    context->FreeValue(s);
    if (JS_IsException(object))
        goto fail1;
    if (!JS_IsUndefined(new_target)) {
        /* set the prototype */
        prototype = context->GetProperty(new_target, JS_ATOM_prototype);
        if (JS_IsException(prototype))
            goto fail1;
        if (!JS_IsObject(prototype)) {
            JSContext *realm;
            context->FreeValue(prototype);
            realm = JS_GetFunctionRealm(context, new_target);
            if (!realm)
                goto fail1;
            prototype = context->DupValue(realm->classPrototype[functionKindToClassId[functionKind]]);
        }
        returnValue = JS_SetPrototypeInternal(context, object, prototype, TRUE);
        context->FreeValue(prototype);
        if (returnValue < 0)
            goto fail1;
    }
    return object;

 fail:
    stringBufferFree(b);
 fail1:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

/* never use except where 'obj' is an Array or a string */
__exception int jsGetLength32(JSContext *context, uint32_t *pres,
                                       JSValueConst object)
{
    JSValue lengthValue;
    lengthValue = context->GetProperty(object, JS_ATOM_length);
    if (JS_IsException(lengthValue)) {
        *pres = 0;
        return -1;
    }
    return JS_ToUint32Free(context, pres, lengthValue);
}

__exception int jsGetLength64(JSContext *context, int64_t *pres,
                                       JSValueConst object)
{
    JSValue lengthValue;
    lengthValue = context->GetProperty(object, JS_ATOM_length);
    if (JS_IsException(lengthValue)) {
        *pres = 0;
        return -1;
    }
    return JS_ToLengthFree(context, pres, lengthValue);
}

void freeArgumentList(JSContext *context, JSValue *tab, uint32_t length)
{
    uint32_t i;
    for(i = 0; i < length; i++) {
        context->FreeValue(tab[i]);
    }
    context->Free(tab);
}

/* XXX: should use ValueArray */
JSValue *buildArgumentList(JSContext *context, uint32_t *plen,
                               JSValueConst arrayArgument)
{
    uint32_t length, i;
    int64_t len64;
    JSValue *tab, returnValue;
    JSObject *p;

    if (arrayArgument.tag() != JS_TAG_OBJECT) {
        context->ThrowTypeError("not a object");
        return NULL;
    }
    if (jsGetLength64(context, &len64, arrayArgument))
        return NULL;
    if (len64 > JS_MAX_LOCAL_VARS) {
        // XXX: check for stack overflow?
        context->ThrowRangeError("too many arguments in function call (only %d allowed)",
                           JS_MAX_LOCAL_VARS);
        return NULL;
    }
    length = len64;
    /* avoid allocating 0 bytes */
    tab = (JSValue *)context->MalloczArray(maximumUint32(1, length), sizeof(tab[0]));
    if (!tab)
        return NULL;
    p = JS_VALUE_GET_OBJ(arrayArgument);
    if ((p->class_id == JS_CLASS_ARRAY || p->class_id == JS_CLASS_ARGUMENTS || p->class_id == JS_CLASS_MAPPED_ARGUMENTS) &&
        p->fastArray &&
        length == p->u.array.count) {
        if (p->class_id == JS_CLASS_MAPPED_ARGUMENTS) {
            for(i = 0; i < length; i++) {
                tab[i] = context->DupValue(*p->u.array.u.variableReferences[i]->pvalue);
            }
        } else {
            for(i = 0; i < length; i++) {
                tab[i] = context->DupValue(p->u.array.u.values[i]);
            }
        }
    } else {
        for(i = 0; i < length; i++) {
            returnValue = context->GetPropertyUint32(arrayArgument, i);
            if (JS_IsException(returnValue)) {
                freeArgumentList(context, tab, i);
                return NULL;
            }
            tab[i] = returnValue;
        }
    }
    *plen = length;
    return tab;
}

/* magic value: 0 = normal apply, 1 = apply for constructor, 2 =
   Reflect.apply */
JSValue jsFunctionApply(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSValueConst thisArgument, arrayArgument;
    uint32_t length;
    JSValue *tab, returnValue;

    if (checkFunction(context, thisValue))
        return JS_EXCEPTION;
    thisArgument = argumentValues[0];
    arrayArgument = argumentValues[1];
    if ((arrayArgument.tag() == JS_TAG_UNDEFINED ||
         arrayArgument.tag() == JS_TAG_NULL) && magic != 2) {
        return context->Call(thisValue, thisArgument, 0, NULL);
    }
    tab = buildArgumentList(context, &length, arrayArgument);
    if (!tab)
        return JS_EXCEPTION;
    if (magic & 1) {
        returnValue = context->CallConstructor2(thisValue, thisArgument, length, (JSValueConst *)tab);
    } else {
        returnValue = context->Call(thisValue, thisArgument, length, (JSValueConst *)tab);
    }
    freeArgumentList(context, tab, length);
    return returnValue;
}

static JSValue jsFunctionCall(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    if (argumentCount <= 0) {
        return context->Call(thisValue, JS_UNDEFINED, 0, NULL);
    } else {
        return context->Call(thisValue, argumentValues[0], argumentCount - 1, argumentValues + 1);
    }
}

static JSValue jsFunctionBind(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    JSBoundFunction *bf;
    JSValue functionObject, name1, lengthValue, prototype;
    JSObject *p;
    int arg_count, i, returnValue;

    if (checkFunction(context, thisValue))
        return JS_EXCEPTION;

    prototype = context->GetPrototype(thisValue);
    if (JS_IsException(prototype))
        return JS_EXCEPTION;
    functionObject = context->NewObjectProtoClass(prototype,
                                 JS_CLASS_BOUND_FUNCTION);
    context->FreeValue(prototype);
    if (JS_IsException(functionObject))
        return JS_EXCEPTION;
    p = JS_VALUE_GET_OBJ(functionObject);
    p->is_constructor = JS_IsConstructor(context, thisValue);
    arg_count = maximumInt(0, argumentCount - 1);
    bf = (JSBoundFunction *)context->Malloc(jsFlexSize(sizeof(*bf), arg_count, sizeof(JSValue)));
    if (!bf)
        goto exception;
    bf->functionObject = context->DupValue(thisValue);
    bf->thisValue = context->DupValue(argumentValues[0]);
    bf->argumentCount = arg_count;
    for(i = 0; i < arg_count; i++) {
        bf->argumentValues[i] = context->DupValue(argumentValues[i + 1]);
    }
    p->u.boundFunction = bf;

    /* XXX: the spec could be simpler by only using GetOwnProperty */
    returnValue = context->GetOwnProperty(NULL, thisValue, JS_ATOM_length);
    if (returnValue < 0)
        goto exception;
    if (!returnValue) {
        lengthValue = context->NewInt32(0);
    } else {
        lengthValue = context->GetProperty(thisValue, JS_ATOM_length);
        if (JS_IsException(lengthValue))
            goto exception;
        if (lengthValue.tag() == JS_TAG_INT) {
            /* most common case */
            int len1 = lengthValue.as_int();
            if (len1 <= arg_count)
                len1 = 0;
            else
                len1 -= arg_count;
            lengthValue = context->NewInt32(len1);
        } else if (lengthValue.normTag() == JS_TAG_FLOAT64) {
            double d = lengthValue.asFloat64();
            if (isnan(d)) {
                d = 0.0;
            } else {
                d = trunc(d);
                if (d <= (double)arg_count)
                    d = 0.0;
                else
                    d -= (double)arg_count; /* also converts -0 to +0 */
            }
            lengthValue = context->NewFloat64(d);
        } else {
            context->FreeValue(lengthValue);
            lengthValue = context->NewInt32(0);
        }
    }
    if (context->DefinePropertyValue(functionObject, JS_ATOM_length,
                               lengthValue, JS_PROP_CONFIGURABLE) < 0)
        goto exception;

    name1 = context->GetProperty(thisValue, JS_ATOM_name);
    if (JS_IsException(name1))
        goto exception;
    if (!JS_IsString(name1)) {
        context->FreeValue(name1);
        name1 = context->AtomToString(JS_ATOM_empty_string);
    }
    name1 = JS_ConcatString3(context, CSTR("bound "), name1, CSTR(""));
    if (JS_IsException(name1))
        goto exception;
    if (context->DefinePropertyValue(functionObject, JS_ATOM_name, name1,
                               JS_PROP_CONFIGURABLE) < 0)
        goto exception;
    return functionObject;
 exception:
    context->FreeValue(functionObject);
    return JS_EXCEPTION;
}

static JSValue js_function_toString(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues)
{
    JSObject *p;
    JSFunctionKindEnum functionKind = JS_FUNC_NORMAL;

    if (checkFunction(context, thisValue))
        return JS_EXCEPTION;

    p = JS_VALUE_GET_OBJ(thisValue);
    if (jsClassHasBytecode(p->class_id)) {
        JSFunctionBytecode *b = p->u.func.functionBytecode;
        if (b->hasDebug && b->debug.source) {
            return context->NewStringLen(b->debug.source, b->debug.sourceLength);
        }
        functionKind = (JSFunctionKindEnum)b->functionKind;
    }
    {
        JSValue name;
        CString pref, suff;

        switch(functionKind) {
        default:
        case JS_FUNC_NORMAL:
            pref = CSTR("function ");
            break;
        case JS_FUNC_GENERATOR:
            pref = CSTR("function *");
            break;
        case JS_FUNC_ASYNC:
            pref = CSTR("async function ");
            break;
        case JS_FUNC_ASYNC_GENERATOR:
            pref = CSTR("async function *");
            break;
        }
        suff = CSTR("() {\n    [native code]\n}");
        if (p->class_id == JS_CLASS_PROXY)
            name = JS_UNDEFINED;
        else
            name = context->GetProperty(thisValue, JS_ATOM_name);
        if (JS_IsUndefined(name))
            name = context->AtomToString(JS_ATOM_empty_string);
        return JS_ConcatString3(context, pref, name, suff);
    }
}

JSValue js_function_hasInstance(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    int returnValue;
    returnValue = context->OrdinaryIsInstanceOf(argumentValues[0], thisValue);
    if (returnValue < 0)
        return JS_EXCEPTION;
    else
        return context->NewBool(returnValue);
}

const JSCFunctionListEntry jsFunctionPrototypeFunctions[] = {
    JS_CFUNC_DEF("call", 1, jsFunctionCall ),
    JS_CFUNC_MAGIC_DEF("apply", 2, jsFunctionApply, 0 ),
    JS_CFUNC_DEF("bind", 1, jsFunctionBind ),
    JS_CFUNC_DEF("toString", 0, js_function_toString ),
    JS_CFUNC_DEF("[Symbol.hasInstance]", 1, js_function_hasInstance ),
    JS_CGETSET_DEF("fileName", js_function_proto_fileName, NULL ),
    JS_CGETSET_MAGIC_DEF("lineNumber", js_function_proto_lineNumber, NULL, 0 ),
    JS_CGETSET_MAGIC_DEF("columnNumber", js_function_proto_lineNumber, NULL, 1 ),
};
