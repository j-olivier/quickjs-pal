/*
 * QuickJS Javascript Engine
 *
 * Error classes
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* forward declarations */
static JSValue js_error_toString(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues);

/* Error class */

static JSValue iteratorToArray(JSContext *context, JSValueConst items)
{
    JSValue iterator, nextMethod = JS_UNDEFINED;
    JSValue v, r = JS_UNDEFINED;
    int64_t k;
    BOOL done;

    iterator = context->GetIterator(items, FALSE);
    if (JS_IsException(iterator))
        goto exception;
    nextMethod = context->GetProperty(iterator, JS_ATOM_next);
    if (JS_IsException(nextMethod))
        goto exception;
    r = context->NewArray();
    if (JS_IsException(r))
        goto exception;
    for (k = 0;; k++) {
        v = context->IteratorNext(iterator, nextMethod, &done);
        if (JS_IsException(v))
            goto exceptionClose;
        if (done)
            break;
        if (JS_DefinePropertyValueInt64(context, r, k, v,
                                        JS_PROP_C_W_E | JS_PROP_THROW) < 0)
            goto exceptionClose;
    }
 done:
    context->FreeValue(nextMethod);
    context->FreeValue(iterator);
    return r;
 exceptionClose:
    context->IteratorClose(iterator, TRUE);
 exception:
    context->FreeValue(r);
    r = JS_EXCEPTION;
    goto done;
}

JSValue jsErrorConstructor(JSContext *context, JSValueConst new_target,
                                    int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSValue object, msg, prototype;
    JSValueConst message, options;
    int arg_index;

    if (JS_IsUndefined(new_target))
        new_target = JS_GetActiveFunction(context);
    prototype = context->GetProperty(new_target, JS_ATOM_prototype);
    if (JS_IsException(prototype))
        return prototype;
    if (!JS_IsObject(prototype)) {
        JSContext *realm;
        JSValueConst proto1;

        context->FreeValue(prototype);
        realm = JS_GetFunctionRealm(context, new_target);
        if (!realm)
            return JS_EXCEPTION;
        if (magic < 0) {
            proto1 = realm->classPrototype[JS_CLASS_ERROR];
        } else {
            proto1 = realm->nativeErrorPrototype[magic];
        }
        prototype = context->DupValue(proto1);
    }
    object = context->NewObjectProtoClass(prototype, JS_CLASS_ERROR);
    context->FreeValue(prototype);
    if (JS_IsException(object))
        return object;
    switch(magic) {
    case JS_AGGREGATE_ERROR:
        arg_index = 1;
        break;
    case JS_SUPPRESSED_ERROR:
        arg_index = 2;
        break;
    default:
        arg_index = 0;
        break;
    }

    message = argumentValues[arg_index++];
    if (!JS_IsUndefined(message)) {
        msg = context->ToString(message);
        if (unlikely(JS_IsException(msg)))
            goto exception;
        if (context->DefinePropertyValue(object, JS_ATOM_message, msg,
                                   JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0)
            goto exception;
    }

    if (arg_index < argumentCount) {
        options = argumentValues[arg_index];
        if (JS_IsObject(options)) {
            JSValue cause;
            int present = JS_TryGetProperty(context, options, JS_ATOM_cause, &cause);
            if (present < 0)
                goto exception;
            if (present) {
                if (context->DefinePropertyValue(object, JS_ATOM_cause, cause,
                                           JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0)
                    goto exception;
            }
        }
    }

    if (magic == JS_AGGREGATE_ERROR) {
        JSValue errorList = iteratorToArray(context, argumentValues[0]);
        if (JS_IsException(errorList))
            goto exception;
        if (context->DefinePropertyValue(object, JS_ATOM_errors, errorList,
                                   JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0)
            goto exception;
    }

    if (magic == JS_SUPPRESSED_ERROR) {
        if (JS_DefinePropertyValueC(context, object, JS_ATOM_error,
                                    argumentValues[0],
                                    JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0)
            goto exception;
        if (JS_DefinePropertyValueC(context, object, JS_ATOM_suppressed,
                                    argumentValues[1],
                                    JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0)
            goto exception;
    }

    /* skip the Error() function in the backtrace */
    buildBacktrace(context, object, NULL, 0, 0, JS_BACKTRACE_FLAG_SKIP_FIRST_LEVEL);
    return object;
 exception:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue js_error_toString(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    JSValue name, msg;

    if (!JS_IsObject(thisValue))
        return context->ThrowTypeErrorNotAnObject();
    name = context->GetProperty(thisValue, JS_ATOM_name);
    if (JS_IsUndefined(name))
        name = context->AtomToString(JS_ATOM_Error);
    else
        name = JS_ToStringFree(context, name);
    if (JS_IsException(name))
        return JS_EXCEPTION;

    msg = context->GetProperty(thisValue, JS_ATOM_message);
    if (JS_IsUndefined(msg))
        msg = context->AtomToString(JS_ATOM_empty_string);
    else
        msg = JS_ToStringFree(context, msg);
    if (JS_IsException(msg)) {
        context->FreeValue(name);
        return JS_EXCEPTION;
    }
    if (!JS_IsEmptyString(name) && !JS_IsEmptyString(msg))
        name = JS_ConcatString3(context, CSTR(""), name, CSTR(": "));
    return JS_ConcatString(context, name, msg);
}

static JSValue jsErrorGetStack(JSContext *context, JSValueConst thisValue)
{
    JSObject *p;

    if (!JS_IsObject(thisValue))
        return context->ThrowTypeErrorNotAnObject();
    p = JS_VALUE_GET_OBJ(thisValue);
    if (p->class_id != JS_CLASS_ERROR)
        return JS_UNDEFINED;
    return context->DupValue(p->u.objectData);
}

static JSValue jsErrorSetStack(JSContext *context, JSValueConst thisValue,
                                  JSValueConst value)
{
    int returnValue;

    if (!JS_IsObject(thisValue))
        return context->ThrowTypeErrorNotAnObject();
    if (!JS_IsString(value))
        return context->ThrowTypeError("Error.prototype.stack setter expects a string");
    if (jsSameValue(context, thisValue, context->classPrototype[JS_CLASS_ERROR]))
        return context->ThrowTypeError("Error.prototype.stack setter called on the home object");
    returnValue = JS_GetOwnPropertyInternal(context, NULL, JS_VALUE_GET_OBJ(thisValue),
                                    JS_ATOM_stack);
    if (returnValue < 0)
        return JS_EXCEPTION;
    if (returnValue == 0) {
        if (JS_DefinePropertyValueC(context, thisValue, JS_ATOM_stack, value,
                                   JS_PROP_C_W_E | JS_PROP_THROW) < 0)
            return JS_EXCEPTION;
    } else {
        if (context->SetPropertyInternal(thisValue, JS_ATOM_stack, context->DupValue(value),
                                   thisValue, JS_PROP_THROW) < 0)
            return JS_EXCEPTION;
    }
    return JS_UNDEFINED;
}

const JSCFunctionListEntry jsErrorPrototypeFunctions[] = {
    JS_CFUNC_DEF("toString", 0, js_error_toString ),
    JS_PROP_STRING_DEF("name", "Error", JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE ),
    JS_PROP_STRING_DEF("message", "", JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE ),
    JS_CGETSET_DEF("stack", jsErrorGetStack, jsErrorSetStack ),
};

/* 2 entries for each native error class */
/* Note: we use an atom to avoid the autoinit definition which does
   not work in get_prop_string() */
const JSCFunctionListEntry jsNativeErrorPrototypeFunctions[] = {
#define DEF(name) \
    JS_PROP_ATOM_DEF("name", name, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE ),\
    JS_PROP_STRING_DEF("message", "", JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE ),
    
    DEF(JS_ATOM_EvalError)
    DEF(JS_ATOM_RangeError)
    DEF(JS_ATOM_ReferenceError)
    DEF(JS_ATOM_SyntaxError)
    DEF(JS_ATOM_TypeError)
    DEF(JS_ATOM_URIError)
    DEF(JS_ATOM_InternalError)
    DEF(JS_ATOM_AggregateError)
    DEF(JS_ATOM_SuppressedError)
#undef DEF
};

static JSValue js_error_isError(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    return context->NewBool(context->IsError(argumentValues[0]));
}

const JSCFunctionListEntry jsErrorFunctions[] = {
    JS_CFUNC_DEF("isError", 1, js_error_isError),
};

/* AggregateError */

/* used by C code. */
JSValue jsAggregateErrorConstructor(JSContext *context,
                                              JSValueConst errors)
{
    JSValue object;

    object = context->NewObjectProtoClass(context->nativeErrorPrototype[JS_AGGREGATE_ERROR],
                                 JS_CLASS_ERROR);
    if (JS_IsException(object))
        return object;
    if (JS_DefinePropertyValueC(context, object, JS_ATOM_errors, errors,
                               JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0) {
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    return object;
}
