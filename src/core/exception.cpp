/*
 * QuickJS Javascript Engine
 *
 * exceptions and errors
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

JSValue JS_GetGlobalObject(JSContext *context)
{
    return context->DupValue(context->globalObject);
}

/* WARNING: obj is freed */
JSValue JSContext::Throw(JSValue object)
{
    JSContext *context = this;
    JSRuntime *runtime = context->runtime;
    context->FreeValue(runtime->current_exception);
    runtime->current_exception = object;
    runtime->currentExceptionIsUncatchable = FALSE;
    return JS_EXCEPTION;
}

/* return the pending exception (cannot be called twice). */
JSValue JSContext::GetException()
{
    JSContext *context = this;
    JSValue value;
    JSRuntime *runtime = context->runtime;
    value = runtime->current_exception;
    runtime->current_exception = JS_UNINITIALIZED;
    return value;
}

JS_BOOL JSContext::HasException()
{
    JSContext *context = this;
    return !JS_IsUninitialized(context->runtime->current_exception);
}

static void dynamicBufferPutLeb128(DynBuf *s, uint32_t v)
{
    uint32_t a;
    for(;;) {
        a = v & 0x7f;
        v >>= 7;
        if (v != 0) {
            dynamicBufferPutc(s, a | 0x80);
        } else {
            dynamicBufferPutc(s, a);
            break;
        }
    }
}

static void dynamicBufferPutSleb128(DynBuf *s, int32_t v1)
{
    uint32_t v = v1;
    dynamicBufferPutLeb128(s, (2 * v) ^ -(v >> 31));
}

static int getLeb128(uint32_t *pval, const uint8_t *buffer,
                      const uint8_t *buf_end)
{
    const uint8_t *pointer = buffer;
    uint32_t v, a, i;
    v = 0;
    for(i = 0; i < 5; i++) {
        if (unlikely(pointer >= buf_end))
            break;
        a = *pointer++;
        v |= (a & 0x7f) << (i * 7);
        if (!(a & 0x80)) {
            *pval = v;
            return pointer - buffer;
        }
    }
    *pval = 0;
    return -1;
}

static int getSleb128(int32_t *pval, const uint8_t *buffer,
                       const uint8_t *buf_end)
{
    int returnValue;
    uint32_t value;
    returnValue = getLeb128(&value, buffer, buf_end);
    if (returnValue < 0) {
        *pval = 0;
        return -1;
    }
    *pval = (value >> 1) ^ -(value & 1);
    return returnValue;
}

/* use pc_value = -1 to get the position of the function definition */
static int findLineNumberBuffer(const uint8_t *buffer, size_t length,
                             uint32_t programCounterValue, int *pcolNumber)
{
    const uint8_t *p_end, *p;
    int newLineNumber, line_num, programCounter, v, returnValue, newColNumber, colNumber;
    uint32_t value;
    unsigned int op;

    if (!buffer)
        goto fail; /* function was stripped */

    p = buffer;
    p_end = p + length;

    /* get the function line and column numbers */
    returnValue = getLeb128(&value, p, p_end);
    if (returnValue < 0)
        goto fail;
    p += returnValue;
    line_num = value + 1;

    returnValue = getLeb128(&value, p, p_end);
    if (returnValue < 0)
        goto fail;
    p += returnValue;
    colNumber = value + 1;

    if (programCounterValue != -1) {
        programCounter = 0;
        while (p < p_end) {
            op = *p++;
            if (op == 0) {
                returnValue = getLeb128(&value, p, p_end);
                if (returnValue < 0)
                    goto fail;
                programCounter += value;
                p += returnValue;
                returnValue = getSleb128(&v, p, p_end);
                if (returnValue < 0)
                    goto fail;
                p += returnValue;
                newLineNumber = line_num + v;
            } else {
                op -= PC2LINE_OP_FIRST;
                programCounter += (op / PC2LINE_RANGE);
                newLineNumber = line_num + (op % PC2LINE_RANGE) + PC2LINE_BASE;
            }
            returnValue = getSleb128(&v, p, p_end);
            if (returnValue < 0)
                goto fail;
            p += returnValue;
            newColNumber = colNumber + v;
            
            if (programCounterValue < programCounter)
                goto done;
            line_num = newLineNumber;
            colNumber = newColNumber;
        }
    }
 done:
    *pcolNumber = colNumber;
    return line_num;
 fail:
    *pcolNumber = 0;
    return 0;
}

static int findLineNumber(JSContext *context, JSFunctionBytecode *b,
                         uint32_t programCounterValue, int *pcolNumber)
{
    if (!b->hasDebug) {
        *pcolNumber = 0;
        return 0;
    }
    return findLineNumberBuffer(b->debug.pc2lineBuffer, b->debug.pc2lineLength, programCounterValue, pcolNumber);
}

/* return a string property without executing arbitrary JS code (used
   when dumping the stack trace or in debug print). */
static const char *getPropertyString(JSContext *context, JSValueConst object, JSAtom property)
{
    JSObject *p;
    JSProperty *propertySlot;
    JSShapeProperty *shapeProperty;
    JSValueConst value;

    if (object.tag() != JS_TAG_OBJECT)
        return NULL;
    p = JS_VALUE_GET_OBJ(object);
    shapeProperty = findOwnProperty(&propertySlot, p, property);
    if (!shapeProperty) {
        /* we look at one level in the prototype to handle the 'name'
           field of the Error objects */
        p = p->shape->prototype;
        if (!p)
            return NULL;
        shapeProperty = findOwnProperty(&propertySlot, p, property);
        if (!shapeProperty)
            return NULL;
    }
    
    if ((shapeProperty->flags & JS_PROP_TMASK) != JS_PROP_NORMAL)
        return NULL;
    value = propertySlot->u.value;
    if (value.tag() != JS_TAG_STRING)
        return NULL;
    return context->ToCString(value);
}


/* if filename != NULL, an additional level is added with the filename
   and line number information (used for parse error). */
void buildBacktrace(JSContext *context, JSValueConst errorValue,
                            const char *filename, int line_num, int colNumber,
                            int backtraceFlags)
{
    JSStackFrame *frame;
    JSValue str, errorObject;
    DynBuf dynamicBuffer;
    const char *functionNameString;
    const char *str1;
    JSObject *p;

    if (!JS_IsObject(errorValue))
        return; /* protection in the out of memory case */

    /* hold a reference: the allocations below can raise an out of memory,
       which frees the current exception, aliased by error_obj in the call
       sites passing rt->current_exception */
    errorObject = context->DupValue(errorValue);
    
    jsDynamicBufferInitialize(context, &dynamicBuffer);
    if (filename) {
        dynamicBufferPrintf(&dynamicBuffer, "    at %s", filename);
        if (line_num != -1)
            dynamicBufferPrintf(&dynamicBuffer, ":%d:%d", line_num, colNumber);
        dynamicBufferPutc(&dynamicBuffer, '\n');
        str = context->NewString(CString::FromNul(filename, CSTRING_MAX_LEN));
        if (JS_IsException(str))
            goto done;
        /* Note: SpiderMonkey does that, could update once there is a standard */
        if (context->DefinePropertyValue(errorObject, JS_ATOM_fileName, str,
                                   JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0 ||
            context->DefinePropertyValue(errorObject, JS_ATOM_lineNumber, context->NewInt32(line_num),
                                   JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0 ||
            context->DefinePropertyValue(errorObject, JS_ATOM_columnNumber, context->NewInt32(colNumber),
                                   JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0) {
            goto done;
        }
    }
    for(frame = context->runtime->currentStackFrame; frame != NULL; frame = frame->previousFrame) {
        if (frame->jsMode & JS_MODE_BACKTRACE_BARRIER)
            break;
        if (backtraceFlags & JS_BACKTRACE_FLAG_SKIP_FIRST_LEVEL) {
            backtraceFlags &= ~JS_BACKTRACE_FLAG_SKIP_FIRST_LEVEL;
            continue;
        }
        functionNameString = getPropertyString(context, frame->currentFunction, JS_ATOM_name);
        if (!functionNameString || functionNameString[0] == '\0')
            str1 = "<anonymous>";
        else
            str1 = functionNameString;
        dynamicBufferPrintf(&dynamicBuffer, "    at %s", str1);
        context->FreeCString(functionNameString);

        p = JS_VALUE_GET_OBJ(frame->currentFunction);
        if (jsClassHasBytecode(p->class_id)) {
            JSFunctionBytecode *b;
            const char *atomString;
            int lineNum1, colNum1;

            b = p->u.func.functionBytecode;
            if (b->hasDebug) {
                int off = b->pc_offset(frame->currentProgramCounter);
                lineNum1 = off > 0 ? findLineNumber(context, b, off - 1, &colNum1) : 0;
                atomString = context->AtomToCString(b->debug.filename);
                dynamicBufferPrintf(&dynamicBuffer, " (%s",
                            atomString ? atomString : "<null>");
                context->FreeCString(atomString);
                if (lineNum1 != 0)
                    dynamicBufferPrintf(&dynamicBuffer, ":%d:%d", lineNum1, colNum1);
                dynamicBufferPutc(&dynamicBuffer, ')');
            }
        } else {
            dynamicBufferPrintf(&dynamicBuffer, " (native)");
        }
        dynamicBufferPutc(&dynamicBuffer, '\n');
    }
    dynamicBufferPutc(&dynamicBuffer, '\0');
    if (dynamicBufferError(&dynamicBuffer))
        str = JS_NULL;
    else
        str = context->NewString(CString::FromNul((const char *)dynamicBuffer.buffer, dynamicBuffer.size));
    dynamicBufferFree(&dynamicBuffer);
    if (context->IsError(errorObject)) {
        p = JS_VALUE_GET_OBJ(errorObject);
        context->FreeValue(p->u.objectData);
        p->u.objectData = str;
    } else {
        context->DefinePropertyValue(errorObject, JS_ATOM_stack, str,
                               JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
    }
 done:
    context->FreeValue(errorObject);
}

/* Note: it is important that no exception is returned by this function */
static BOOL isBacktraceNeeded(JSContext *context, JSValueConst object)
{
    JSObject *p;
    if (object.tag() != JS_TAG_OBJECT)
        return FALSE;
    p = JS_VALUE_GET_OBJ(object);
    if (p->class_id != JS_CLASS_ERROR)
        return FALSE;
    if (!JS_IsUndefined(p->u.objectData))
        return FALSE;
    return TRUE;
}

JSValue JSContext::NewError()
{
    JSContext *context = this;
    return context->NewObjectClass(JS_CLASS_ERROR);
}

JSValue JSContext::ThrowError2(JSErrorEnum error_num, const char *format, va_list ap, BOOL addBacktrace)
{
    JSContext *context = this;
    char buffer[256];
    JSValue object, returnValue;

    vsnprintf(buffer, sizeof(buffer), format, ap);
    object = context->NewObjectProtoClass(context->nativeErrorPrototype[error_num],
                                 JS_CLASS_ERROR);
    if (unlikely(JS_IsException(object))) {
        /* out of memory: throw JS_NULL to avoid recursing */
        object = JS_NULL;
    } else {
        context->DefinePropertyValue(object, JS_ATOM_message,
                               context->NewString(CString::FromArray(buffer)),
                               JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
        if (addBacktrace) {
            buildBacktrace(context, object, NULL, 0, 0, 0);
        }
    }
    returnValue = context->Throw(object);
    return returnValue;
}

JSValue JSContext::ThrowError(JSErrorEnum error_num, const char *format, va_list ap)
{
    JSContext *context = this;
    JSRuntime *runtime = context->runtime;
    JSStackFrame *frame;
    BOOL addBacktrace;

    /* the backtrace is added later if called from a bytecode function */
    frame = runtime->currentStackFrame;
    addBacktrace = !runtime->inOutOfMemory &&
        (!frame || (JS_GetFunctionBytecode(frame->currentFunction) == NULL));
    return context->ThrowError2(error_num, format, ap, addBacktrace);
}

JSValue JSContext::ThrowSyntaxError(const char *format, ...)
{
    JSContext *context = this;
    JSValue value;
    va_list ap;

    va_start(ap, format);
    value = context->ThrowError(JS_SYNTAX_ERROR, format, ap);
    va_end(ap);
    return value;
}

JSValue JSContext::ThrowTypeError(const char *format, ...)
{
    JSContext *context = this;
    JSValue value;
    va_list ap;

    va_start(ap, format);
    value = context->ThrowError(JS_TYPE_ERROR, format, ap);
    va_end(ap);
    return value;
}

int JSContext::ThrowTypeErrorOrFalse(int flags, const char *format, ...)
{
    JSContext *context = this;
    va_list ap;

    if ((flags & JS_PROP_THROW) ||
        ((flags & JS_PROP_THROW_STRICT) && isStrictMode(context))) {
        va_start(ap, format);
        context->ThrowError(JS_TYPE_ERROR, format, ap);
        va_end(ap);
        return -1;
    } else {
        return FALSE;
    }
}

/* %s is replaced by the name of 'atom'. */
JSValue JSContext::ThrowTypeErrorAtom(const char *format, JSAtom atom)
{
    char buffer[ATOM_GET_STR_BUF_SIZE];
    return ThrowTypeError(format, JS_AtomGetStr(this, buffer, sizeof(buffer), atom));
}

JSValue JSContext::ThrowSyntaxErrorAtom(const char *format, JSAtom atom)
{
    char buffer[ATOM_GET_STR_BUF_SIZE];
    return ThrowSyntaxError(format, JS_AtomGetStr(this, buffer, sizeof(buffer), atom));
}

int JSContext::ThrowTypeErrorReadOnly(int flags, JSAtom atom)
{
    JSContext *context = this;
    if ((flags & JS_PROP_THROW) ||
        ((flags & JS_PROP_THROW_STRICT) && isStrictMode(context))) {
        context->ThrowTypeErrorAtom("'%s' is read-only", atom);
        return -1;
    } else {
        return FALSE;
    }
}

JSValue JSContext::ThrowReferenceError(const char *format, ...)
{
    JSContext *context = this;
    JSValue value;
    va_list ap;

    va_start(ap, format);
    value = context->ThrowError(JS_REFERENCE_ERROR, format, ap);
    va_end(ap);
    return value;
}

JSValue JSContext::ThrowRangeError(const char *format, ...)
{
    JSContext *context = this;
    JSValue value;
    va_list ap;

    va_start(ap, format);
    value = context->ThrowError(JS_RANGE_ERROR, format, ap);
    va_end(ap);
    return value;
}

JSValue JSContext::ThrowInternalError(const char *format, ...)
{
    JSContext *context = this;
    JSValue value;
    va_list ap;

    va_start(ap, format);
    value = context->ThrowError(JS_INTERNAL_ERROR, format, ap);
    va_end(ap);
    return value;
}

JSValue JSContext::ThrowOutOfMemory()
{
    JSContext *context = this;
    JSRuntime *runtime = context->runtime;
    if (!runtime->inOutOfMemory) {
        runtime->inOutOfMemory = TRUE;
        context->ThrowInternalError("out of memory");
        runtime->inOutOfMemory = FALSE;
    }
    return JS_EXCEPTION;
}

JSValue JSContext::ThrowStackOverflow()
{
    JSContext *context = this;
    return context->ThrowInternalError("stack overflow");
}

JSValue JSContext::ThrowTypeErrorNotAnObject()
{
    JSContext *context = this;
    return context->ThrowTypeError("not an object");
}

JSValue JSContext::ThrowTypeErrorNotAConstructor(JSValueConst functionObject)
{
    JSContext *context = this;
    const char *name;
    if (!JS_IsFunction(context, functionObject))
        goto fail;
    name = getPropertyString(context, functionObject, JS_ATOM_name);
    if (!name) {
    fail:
        return context->ThrowTypeError("not a constructor");
    }
    context->ThrowTypeError("%s is not a constructor", name);
    context->FreeCString(name);
    return JS_EXCEPTION;
}

JSValue JSContext::ThrowTypeErrorNotASymbol()
{
    JSContext *context = this;
    return context->ThrowTypeError("not a symbol");
}

JSValue JSContext::ThrowReferenceErrorNotDefined(JSAtom name)
{
    JSContext *context = this;
    char buffer[ATOM_GET_STR_BUF_SIZE];
    return context->ThrowReferenceError("'%s' is not defined",
                                  JS_AtomGetStr(context, buffer, sizeof(buffer), name));
}

JSValue JSContext::ThrowReferenceErrorUninitialized(JSAtom name)
{
    JSContext *context = this;
    char buffer[ATOM_GET_STR_BUF_SIZE];
    return context->ThrowReferenceError("%s is not initialized",
                                  name == JS_ATOM_NULL ? "lexical variable" :
                                  JS_AtomGetStr(context, buffer, sizeof(buffer), name));
}

JSValue JSContext::ThrowReferenceErrorUninitialized2(JSFunctionBytecode *b, int index, BOOL isReference)
{
    JSContext *context = this;
    JSAtom atom = JS_ATOM_NULL;
    if (isReference) {
        atom = b->closureVariable[index].var_name;
    } else {
        /* not present if the function is stripped and contains no eval() */
        if (b->vardefs)
            atom = b->vardefs[b->arg_count + index].var_name;
    }
    return context->ThrowReferenceErrorUninitialized(atom);
}

JSValue JSContext::ThrowTypeErrorInvalidClass(int class_id)
{
    JSContext *context = this;
    JSRuntime *runtime = context->runtime;
    JSAtom name;
    name = runtime->classArray[class_id].class_name;
    return context->ThrowTypeErrorAtom("%s object expected", name);
}

void JSContext::ThrowInterrupted()
{
    JSContext *context = this;
    context->ThrowInternalError("interrupted");
    context->SetUncatchableException(TRUE);
}

void JSRuntime::RecordFatalError(int32_t code, const char *format, va_list ap)
{
    JSRuntime *runtime = this;
    vsnprintf(runtime->fatalErrorMsg, sizeof(runtime->fatalErrorMsg), format, ap);
    runtime->fatal_error = TRUE;
    runtime->fatalErrorCode = code;
}

void JSRuntime::ThrowFatalError(int32_t code, const char *format, ...)
{
    JSRuntime *runtime = this;
    va_list ap;

    va_start(ap, format);
    runtime->RecordFatalError(code, format, ap);
    va_end(ap);
}

JSValue JSContext::ThrowFatalError(int32_t code, const char *format, ...)
{
    JSContext *context = this;
    JSRuntime *runtime = context->runtime;
    va_list ap;

    va_start(ap, format);
    runtime->RecordFatalError(code, format, ap);
    va_end(ap);
    context->ThrowInternalError("%s", runtime->fatalErrorMsg);
    /* a script try/catch must not catch a fatal engine error and keep running. */
    context->SetUncatchableException(TRUE);
    return JS_EXCEPTION;
}

JS_BOOL JSRuntime::HasFatalError()
{
    JSRuntime *runtime = this;
    return runtime->fatal_error;
}

int32_t JSRuntime::GetFatalErrorCode()
{
    JSRuntime *runtime = this;
    return runtime->fatalErrorCode;
}

const char *JSRuntime::GetFatalErrorMessage()
{
    JSRuntime *runtime = this;
    return runtime->fatalErrorMsg;
}

noInline __exception int __js_poll_interrupts(JSContext *context)
{
    JSRuntime *runtime = context->runtime;
    context->interruptCounter = JS_INTERRUPT_COUNTER_INIT;
    if (runtime->interruptHandler) {
        if (runtime->interruptHandler(runtime, runtime->interruptOpaque)) {
            context->ThrowInterrupted();
            return -1;
        }
    }
    return 0;
}

