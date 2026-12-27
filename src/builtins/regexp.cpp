/*
 * QuickJS Javascript Engine
 *
 * RegExp
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* forward declarations */
static JSValue jsCompileRegexp(JSContext *context, JSValueConst pattern,
                                 JSValueConst flags);
static JSValue js_regexp_toString(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues);

/* RegExp */

void jsRegexpFinalizer(JSRuntime *runtime, JSValue value)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSRegExp *re = &p->u.regexp;
    if (re->bytecode != NULL)
        runtime->FreeValue(JS_MKPTR(JS_TAG_STRING, re->bytecode));
    if (re->pattern != NULL)
        runtime->FreeValue(JS_MKPTR(JS_TAG_STRING, re->pattern));
}

/* create a string containing the RegExp bytecode */
static JSValue jsCompileRegexp(JSContext *context, JSValueConst pattern,
                                 JSValueConst flags)
{
    const char *str;
    int reFlags, mask;
    uint8_t *reBytecodeBuffer;
    size_t i, length;
    int reBytecodeLength;
    JSValue returnValue;
    char error_msg[64];

    reFlags = 0;
    if (!JS_IsUndefined(flags)) {
        str = context->ToCStringLen(&length, flags);
        if (!str)
            return JS_EXCEPTION;
        /* XXX: re_flags = LRE_FLAG_OCTAL unless strict mode? */
        for (i = 0; i < length; i++) {
            switch(str[i]) {
            case 'd':
                mask = LRE_FLAG_INDICES;
                break;
            case 'g':
                mask = LRE_FLAG_GLOBAL;
                break;
            case 'i':
                mask = LRE_FLAG_IGNORECASE;
                break;
            case 'm':
                mask = LRE_FLAG_MULTILINE;
                break;
            case 's':
                mask = LRE_FLAG_DOTALL;
                break;
            case 'u':
                mask = LRE_FLAG_UNICODE;
                break;
            case 'v':
                mask = LRE_FLAG_UNICODE_SETS;
                break;
            case 'y':
                mask = LRE_FLAG_STICKY;
                break;
            default:
                goto badFlags;
            }
            if ((reFlags & mask) != 0) {
            badFlags:
                context->FreeCString(str);
                goto badFlags1;
            }
            reFlags |= mask;
        }
        context->FreeCString(str);
    }

    /* 'u' and 'v' cannot be both set */
    if ((reFlags & LRE_FLAG_UNICODE_SETS) && (reFlags & LRE_FLAG_UNICODE)) {
    badFlags1:
        return context->ThrowSyntaxError("invalid regular expression flags");
    }
    
    str = context->ToCStringLen2(&length, pattern, !(reFlags & (LRE_FLAG_UNICODE | LRE_FLAG_UNICODE_SETS)));
    if (!str)
        return JS_EXCEPTION;
    reBytecodeBuffer = lreCompile(&reBytecodeLength, error_msg,
                                  sizeof(error_msg), str, length, reFlags, context);
    context->FreeCString(str);
    if (!reBytecodeBuffer) {
        context->ThrowSyntaxError("%s", error_msg);
        return JS_EXCEPTION;
    }

    returnValue = jsNewString8Length(context, (const char *)reBytecodeBuffer, reBytecodeLength);
    context->Free(reBytecodeBuffer);
    return returnValue;
}

/* fast regexp creation */
JSValue JS_NewRegexp(JSContext *context, JSValue pattern, JSValue byteCode)
{
    JSValue object;
    JSProperty props[1];
    JSObject *p;
    JSRegExp *re;

    /* sanity check */
    if (unlikely(byteCode.tag() != JS_TAG_STRING ||
                 pattern.tag() != JS_TAG_STRING)) {
        context->ThrowTypeError("string expected");
        goto fail;
    }
    props[0].u.value = context->NewInt32(0); /* lastIndex */
    object = JS_NewObjectFromShape(context, jsDuplicateShape(context->regexpShape), JS_CLASS_REGEXP, props);
    if (JS_IsException(object))
        goto fail;
    p = JS_VALUE_GET_OBJ(object);
    re = &p->u.regexp;
    re->pattern = JS_VALUE_GET_STRING(pattern);
    re->bytecode = JS_VALUE_GET_STRING(byteCode);
    return object;
 fail:
    context->FreeValue(byteCode);
    context->FreeValue(pattern);
    return JS_EXCEPTION;
}

/* set the RegExp fields */
static JSValue jsRegexpSetInternal(JSContext *context,
                                      JSValue object,
                                      JSValue pattern, JSValue byteCode)
{
    JSObject *p;
    JSRegExp *re;

    /* sanity check */
    if (unlikely(byteCode.tag() != JS_TAG_STRING ||
                 pattern.tag() != JS_TAG_STRING)) {
        context->ThrowTypeError("string expected");
        context->FreeValue(object);
        context->FreeValue(byteCode);
        context->FreeValue(pattern);
        return JS_EXCEPTION;
    }

    p = JS_VALUE_GET_OBJ(object);
    re = &p->u.regexp;
    re->pattern = JS_VALUE_GET_STRING(pattern);
    re->bytecode = JS_VALUE_GET_STRING(byteCode);
    /* Note: cannot fail because the field is preallocated */
    context->DefinePropertyValue(object, JS_ATOM_lastIndex, context->NewInt32(0),
                           JS_PROP_WRITABLE);
    return object;
}

static JSRegExp *jsGetRegexp(JSContext *context, JSValueConst object, BOOL throw_error)
{
    if (object.tag() == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(object);
        if (p->class_id == JS_CLASS_REGEXP)
            return &p->u.regexp;
    }
    if (throw_error) {
        context->ThrowTypeErrorInvalidClass(JS_CLASS_REGEXP);
    }
    return NULL;
}

/* return < 0 if exception or TRUE/FALSE */
int jsIsRegexp(JSContext *context, JSValueConst object)
{
    JSValue m;

    if (!JS_IsObject(object))
        return FALSE;
    m = context->GetProperty(object, JS_ATOM_Symbol_match);
    if (JS_IsException(m))
        return -1;
    if (!JS_IsUndefined(m))
        return JS_ToBoolFree(context, m);
    return jsGetRegexp(context, object, FALSE) != NULL;
}

static JSValue jsRegexpConstructor(JSContext *context, JSValueConst new_target,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSValue pattern, flags, byteCode, value, object = JS_UNDEFINED;
    JSValueConst pat, flags1;
    JSRegExp *re;
    int patIsRegexp;

    pat = argumentValues[0];
    flags1 = argumentValues[1];
    patIsRegexp = jsIsRegexp(context, pat);
    if (patIsRegexp < 0)
        return JS_EXCEPTION;
    if (JS_IsUndefined(new_target)) {
        /* called as a function */
        new_target = JS_GetActiveFunction(context);
        if (patIsRegexp && JS_IsUndefined(flags1)) {
            JSValue constructor;
            BOOL result;
            constructor = context->GetProperty(pat, JS_ATOM_constructor);
            if (JS_IsException(constructor))
                return constructor;
            result = jsSameValue(context, constructor, new_target);
            context->FreeValue(constructor);
            if (result)
                return context->DupValue(pat);
        }
    }
    re = jsGetRegexp(context, pat, FALSE);
    flags = JS_UNDEFINED;
    if (re) {
        pattern = context->DupValue(JS_MKPTR(JS_TAG_STRING, re->pattern));
        if (JS_IsUndefined(flags1)) {
            byteCode = context->DupValue(JS_MKPTR(JS_TAG_STRING, re->bytecode));
            object = context->CreateFromConstructor(new_target, JS_CLASS_REGEXP);
            if (JS_IsException(object))
                goto fail;
            goto noCompilation;
        } else {
            flags = context->DupValue(flags1);
        }
    } else {
        if (patIsRegexp) {
            pattern = context->GetProperty(pat, JS_ATOM_source);
            if (JS_IsException(pattern))
                goto fail;
            if (JS_IsUndefined(flags1)) {
                flags = context->GetProperty(pat, JS_ATOM_flags);
                if (JS_IsException(flags))
                    goto fail;
            } else {
                flags = context->DupValue(flags1);
            }
        } else {
            pattern = context->DupValue(pat);
            flags = context->DupValue(flags1);
        }
        if (JS_IsUndefined(pattern)) {
            pattern = context->AtomToString(JS_ATOM_empty_string);
        } else {
            value = pattern;
            pattern = context->ToString(value);
            context->FreeValue(value);
            if (JS_IsException(pattern))
                goto fail;
        }
    }
    object = context->CreateFromConstructor(new_target, JS_CLASS_REGEXP);
    if (JS_IsException(object))
        goto fail;
    byteCode = jsCompileRegexp(context, pattern, flags);
    if (JS_IsException(byteCode))
        goto fail;
    context->FreeValue(flags);
 noCompilation:
    return jsRegexpSetInternal(context, object, pattern, byteCode);
 fail:
    context->FreeValue(pattern);
    context->FreeValue(flags);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue jsRegexpCompile(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    JSRegExp *re1, *re;
    JSValueConst pattern1, flags1;
    JSValue byteCode, pattern;

    re = jsGetRegexp(context, thisValue, TRUE);
    if (!re)
        return JS_EXCEPTION;
    pattern1 = argumentValues[0];
    flags1 = argumentValues[1];
    re1 = jsGetRegexp(context, pattern1, FALSE);
    if (re1) {
        if (!JS_IsUndefined(flags1))
            return context->ThrowTypeError("flags must be undefined");
        pattern = context->DupValue(JS_MKPTR(JS_TAG_STRING, re1->pattern));
        byteCode = context->DupValue(JS_MKPTR(JS_TAG_STRING, re1->bytecode));
    } else {
        byteCode = JS_UNDEFINED;
        if (JS_IsUndefined(pattern1))
            pattern = context->AtomToString(JS_ATOM_empty_string);
        else
            pattern = context->ToString(pattern1);
        if (JS_IsException(pattern))
            goto fail;
        byteCode = jsCompileRegexp(context, pattern, flags1);
        if (JS_IsException(byteCode))
            goto fail;
    }
    context->FreeValue(JS_MKPTR(JS_TAG_STRING, re->pattern));
    context->FreeValue(JS_MKPTR(JS_TAG_STRING, re->bytecode));
    re->pattern = JS_VALUE_GET_STRING(pattern);
    re->bytecode = JS_VALUE_GET_STRING(byteCode);
    if (context->SetProperty(thisValue, JS_ATOM_lastIndex,
                       context->NewInt32(0)) < 0)
        return JS_EXCEPTION;
    return context->DupValue(thisValue);
 fail:
    context->FreeValue(pattern);
    context->FreeValue(byteCode);
    return JS_EXCEPTION;
}

static JSValue jsRegexpGetSource(JSContext *context, JSValueConst thisValue)
{
    JSRegExp *re;
    JSString *p;
    StringBuffer bS, *b = &bS;
    int i, n, c, c2, bra;

    if (thisValue.tag() != JS_TAG_OBJECT)
        return context->ThrowTypeErrorNotAnObject();

    if (jsSameValue(context, thisValue, context->classPrototype[JS_CLASS_REGEXP]))
        goto emptyRegex;

    re = jsGetRegexp(context, thisValue, TRUE);
    if (!re)
        return JS_EXCEPTION;

    p = re->pattern;

    if (p->length == 0) {
    emptyRegex:
        return jsNewString8(context, CSTR("(?:)"));
    }
    stringBufferInit2(context, b, p->length, p->isWideChar);

    /* Escape '/' and newline sequences as needed */
    bra = 0;
    for (i = 0, n = p->length; i < n;) {
        c2 = -1;
        switch (c = stringGet(p, i++)) {
        case '\\':
            if (i < n)
                c2 = stringGet(p, i++);
            break;
        case ']':
            bra = 0;
            break;
        case '[':
            if (!bra) {
                if (i < n && stringGet(p, i) == ']')
                    c2 = stringGet(p, i++);
                bra = 1;
            }
            break;
        case '\n':
            c = '\\';
            c2 = 'n';
            break;
        case '\r':
            c = '\\';
            c2 = 'r';
            break;
        case '/':
            if (!bra) {
                c = '\\';
                c2 = '/';
            }
            break;
        }
        stringBufferPutc16(b, c);
        if (c2 >= 0)
            stringBufferPutc16(b, c2);
    }
    return stringBufferEnd(b);
}

static JSValue jsRegexpGetFlag(JSContext *context, JSValueConst thisValue, int mask)
{
    JSRegExp *re;
    int flags;

    if (thisValue.tag() != JS_TAG_OBJECT)
        return context->ThrowTypeErrorNotAnObject();

    re = jsGetRegexp(context, thisValue, FALSE);
    if (!re) {
        if (jsSameValue(context, thisValue, context->classPrototype[JS_CLASS_REGEXP]))
            return JS_UNDEFINED;
        else
            return context->ThrowTypeErrorInvalidClass(JS_CLASS_REGEXP);
    }

    flags = lreGetFlags(re->bytecode->u.str8);
    return context->NewBool(flags & mask);
}

#define RE_FLAG_COUNT 8

static JSValue jsRegexpGetFlags(JSContext *context, JSValueConst thisValue)
{
    char str[RE_FLAG_COUNT], *p = str;
    int result, i;
    static const int flagAtom[RE_FLAG_COUNT] = {
        JS_ATOM_hasIndices,
        JS_ATOM_global,
        JS_ATOM_ignoreCase,
        JS_ATOM_multiline,
        JS_ATOM_dotAll,
        JS_ATOM_unicode,
        JS_ATOM_unicodeSets,
        JS_ATOM_sticky,
    };
    static const char flagChar[RE_FLAG_COUNT] = { 'd', 'g', 'i', 'm', 's', 'u', 'v', 'y' };
    
    if (thisValue.tag() != JS_TAG_OBJECT)
        return context->ThrowTypeErrorNotAnObject();

    for(i = 0; i < RE_FLAG_COUNT; i++) {
        result = JS_ToBoolFree(context, context->GetProperty(thisValue, flagAtom[i]));
        if (result < 0)
            goto exception;
        if (result)
            *p++ = flagChar[i];
    }
    return context->NewStringLen(str, p - str);

exception:
    return JS_EXCEPTION;
}

static JSValue js_regexp_toString(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    JSValue pattern, flags;
    StringBuffer bS, *b = &bS;

    if (!JS_IsObject(thisValue))
        return context->ThrowTypeErrorNotAnObject();

    stringBufferInitialize(context, b, 0);
    stringBufferPutc8(b, '/');
    pattern = context->GetProperty(thisValue, JS_ATOM_source);
    if (stringBufferConcatValueFree(b, pattern))
        goto fail;
    stringBufferPutc8(b, '/');
    flags = context->GetProperty(thisValue, JS_ATOM_flags);
    if (stringBufferConcatValueFree(b, flags))
        goto fail;
    return stringBufferEnd(b);

fail:
    stringBufferFree(b);
    return JS_EXCEPTION;
}

int lreCheckStackOverflow(void *opaque, size_t allocaSize)
{
    JSContext *context = (JSContext *)opaque;
    return context->runtime->CheckStackOverflow(allocaSize);
}

int lreCheckTimeout(void *opaque)
{
    JSContext *context = (JSContext *)opaque;
    JSRuntime *runtime = context->runtime;
    return (runtime->interruptHandler && 
            runtime->interruptHandler(runtime, runtime->interruptOpaque));
}

void *lreReallocate(void *opaque, void *pointer, size_t size)
{
    JSContext *context = (JSContext *)opaque;
    /* No JS exception is raised here */
    return context->runtime->Realloc(pointer, size);
}

static JSValue jsRegexpEscape(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    JSValue str;
    StringBuffer bS, *b = &bS;
    JSString *p;
    uint32_t c;
    char s[16];
    int i, i0;
    
    if (!JS_IsString(argumentValues[0]))
        return context->ThrowTypeError("not a string");
    str = context->ToString(argumentValues[0]); /* must call it to linearlize ropes */
    if (JS_IsException(str))
        return JS_EXCEPTION;
    p = JS_VALUE_GET_STRING(str);
    stringBufferInit2(context, b, 0, p->isWideChar);
    for (i = 0; i < p->length; ) {
        i0 = i;
        c = stringGetc(p, &i);
        if (c < 33) {
            if (c >= 9 && c <= 13) {
                stringBufferPutc8(b, '\\');
                stringBufferPutc8(b, "tnvfr"[c - 9]);
            } else {
                goto hex2;
            }
        } else if (c < 128) {
            if ((c >= '0' && c <= '9')
             || (c >= 'A' && c <= 'Z')
             || (c >= 'a' && c <= 'z')) {
                if (i0 == 0)
                    goto hex2;
            } else if (strchr(",-=<>#&!%:;@~'`\"", c)) {
                goto hex2;
            } else if (c != '_') {
                stringBufferPutc8(b, '\\');
            }
            stringBufferPutc8(b, c);
        } else if (c < 256) {
        hex2:
            stringBufferPuts8(b, CString(s, snprintf(s, sizeof(s), "\\x%02x", c)));
        } else if (isSurrogate(c) || lreIsSpace(c)) {
            stringBufferPuts8(b, CString(s, snprintf(s, sizeof(s), "\\u%04x", c)));
        } else {
            stringBufferPutc(b, c);
        }
    }
    context->FreeValue(str);
    return stringBufferEnd(b);
}

/* this_val must be of JS_CLASS_REGEXP */
static forceInline int js_regexp_get_lastIndex(JSContext *context, int64_t *plastIndex,
                                                JSValueConst thisValue)
{
    JSObject *p = JS_VALUE_GET_OBJ(thisValue);
    
    /* lastIndex is always the first property (it is not configurable) */
    if (likely(p->property[0].u.value.tag() == JS_TAG_INT)) {
        *plastIndex = maximumInt(p->property[0].u.value.as_int(), 0);
        return 0;
    } else {
        return JS_ToLengthFree(context, plastIndex, context->DupValue(p->property[0].u.value));
    }
}

/* this_val must be of JS_CLASS_REGEXP */
static forceInline int js_regexp_set_lastIndex(JSContext *context, JSValueConst thisValue,
                                                int lastIndex)
{
    JSObject *p = JS_VALUE_GET_OBJ(thisValue);
    
    /* lastIndex is always the first property (it is not configurable) */
    if (likely(p->property[0].u.value.tag() == JS_TAG_INT &&
               (getShapeProperty(p->shape)->flags & JS_PROP_WRITABLE))) {
        set_value(context, &p->property[0].u.value, context->NewInt32(lastIndex));
    } else {
        if (context->SetProperty(thisValue, JS_ATOM_lastIndex,
                           context->NewInt32(lastIndex)) < 0)
            return -1;
    }
    return 0;
}

static JSValue jsRegexpExec(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues)
{
    JSRegExp *re = jsGetRegexp(context, thisValue, TRUE);
    JSString *str;
    JSValue t, returnValue, stringValue, object, groups;
    JSValue indices, indicesGroups;
    uint8_t *reBytecode;
    uint8_t **capture, *stringBuffer;
    int registerCode, captureCount, shift, i, reFlags, allocateCount;
    int64_t lastIndex;
    const char *groupNamePointer;
    JSObject *pObject;
    JSAtom groupName;
    
    if (!re)
        return JS_EXCEPTION;

    stringValue = context->ToString(argumentValues[0]);
    if (JS_IsException(stringValue))
        return JS_EXCEPTION;

    returnValue = JS_EXCEPTION;
    object = JS_NULL;
    groups = JS_UNDEFINED;
    indices = JS_UNDEFINED;
    indicesGroups = JS_UNDEFINED;
    capture = NULL;
    groupName = JS_ATOM_NULL;
    
    if (js_regexp_get_lastIndex(context, &lastIndex, thisValue))
        goto fail;

    reBytecode = re->bytecode->u.str8;
    reFlags = lreGetFlags(reBytecode);
    if ((reFlags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY)) == 0) {
        lastIndex = 0;
    }
    str = JS_VALUE_GET_STRING(stringValue);
    allocateCount = lreGetAllocateCount(reBytecode);
    if (allocateCount > 0) {
        capture = (uint8_t **)context->MallocArray(allocateCount, sizeof(capture[0]));
        if (!capture)
            goto fail;
    }
    captureCount = lreGetCaptureCount(reBytecode);
    shift = str->isWideChar;
    stringBuffer = str->u.str8;
    if (lastIndex > str->length) {
        registerCode = 2;
    } else {
        registerCode = lreExec(capture, reBytecode,
                      stringBuffer, lastIndex, str->length,
                      shift, context);
    }
    if (registerCode != 1) {
        if (registerCode >= 0) {
            if (registerCode == 2 || (reFlags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY))) {
                if (js_regexp_set_lastIndex(context, thisValue, 0) < 0)
                    goto fail;
            }
        } else {
            if (registerCode == LRE_RET_TIMEOUT) {
                context->ThrowInterrupted();
            } else if (registerCode == LRE_RET_BAD_ARGS) {
                context->ThrowInternalError("invalid regexp execution arguments");
            } else {
                context->ThrowInternalError("out of memory in regexp execution");
            }
            goto fail;
        }
    } else {
        int propertyFlags;
        JSProperty props[4];
        
        if (reFlags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY)) {
            if (js_regexp_set_lastIndex(context, thisValue,
                                        (capture[1] - stringBuffer) >> shift) < 0)
                goto fail;
        }
        propertyFlags = JS_PROP_C_W_E | JS_PROP_THROW;
        groupNamePointer = lreGetGroupnames(reBytecode);
        if (groupNamePointer) {
            groups = context->NewObjectProto(JS_NULL);
            if (JS_IsException(groups))
                goto fail;
        }
        if (reFlags & LRE_FLAG_INDICES) {
            indices = context->NewArray();
            if (JS_IsException(indices))
                goto fail;
            if (groupNamePointer) {
                indicesGroups = context->NewObjectProto(JS_NULL);
                if (JS_IsException(indicesGroups))
                    goto fail;
            }
        }

        props[0].u.value = context->NewInt32(captureCount); /* length */
        props[1].u.value = context->NewInt32((capture[0] - stringBuffer) >> shift); /* index */
        props[2].u.value = stringValue; /* input */
        props[3].u.value = context->DupValue(groups); /* groups */

        stringValue = JS_UNDEFINED;
        object = JS_NewObjectFromShape(context, jsDuplicateShape(context->regexpResultShape),
                                    JS_CLASS_ARRAY, props);
        if (JS_IsException(object))
            goto fail;

        pObject = JS_VALUE_GET_OBJ(object);
        if (expandFastArray(context, pObject, captureCount))
            goto fail;
        
        for(i = 0; i < captureCount; i++) {
            uint8_t **match = &capture[2 * i];
            int start = -1;
            int end = -1;
            JSValue value;

            if (groupNamePointer && i > 0) {
                if (*groupNamePointer) {
                    /* XXX: slow, should create a shape when the regexp is
                       compiled */
                    groupName = context->NewAtom(CString::FromNul(groupNamePointer, CSTRING_MAX_LEN));
                    if (groupName == JS_ATOM_NULL)
                        goto fail;
                }
                groupNamePointer += strlen(groupNamePointer) + LRE_GROUP_NAME_TRAILER_LEN;
            }

            if (match[0] && match[1]) {
                start = (match[0] - stringBuffer) >> shift;
                end = (match[1] - stringBuffer) >> shift;
            }

            if (!JS_IsUndefined(indices)) {
                value = JS_UNDEFINED;
                if (start != -1) {
                    value = context->NewArray();
                    if (JS_IsException(value))
                        goto fail;
                    if (context->DefinePropertyValueUint32(value, 0,
                                                     context->NewInt32(start),
                                                     propertyFlags) < 0) {
                        context->FreeValue(value);
                        goto fail;
                    }
                    if (context->DefinePropertyValueUint32(value, 1,
                                                     context->NewInt32(end),
                                                     propertyFlags) < 0) {
                        context->FreeValue(value);
                        goto fail;
                    }
                }
                if (groupName != JS_ATOM_NULL) {
                    /* JS_HasProperty() cannot fail here */
                    if (!JS_IsUndefined(value) ||
                        !context->HasProperty(indicesGroups, groupName)) {
                        if (JS_DefinePropertyValueC(context, indicesGroups,
                                                    groupName, value, propertyFlags) < 0) {
                            context->FreeValue(value);
                            goto fail;
                        }
                    }
                }
                if (context->DefinePropertyValueUint32(indices, i, value,
                                                 propertyFlags) < 0) {
                    goto fail;
                }
            }

            value = JS_UNDEFINED;
            if (start != -1) {
                value = jsSubtractString(context, str, start, end);
                if (JS_IsException(value))
                    goto fail;
            }

            if (groupName != JS_ATOM_NULL) {
                /* JS_HasProperty() cannot fail here */
                if (!JS_IsUndefined(value) ||
                    !context->HasProperty(groups, groupName)) {
                    if (JS_DefinePropertyValueC(context, groups, groupName,
                                                value, propertyFlags) < 0) {
                        context->FreeValue(value);
                        goto fail;
                    }
                }
                context->FreeAtom(groupName);
                groupName = JS_ATOM_NULL;
            }
            pObject->u.array.u.values[pObject->u.array.count++] = value;
        }

        if (!JS_IsUndefined(indices)) {
            t = indicesGroups, indicesGroups = JS_UNDEFINED;
            if (context->DefinePropertyValue(indices, JS_ATOM_groups,
                                       t, propertyFlags) < 0) {
                goto fail;
            }
            t = indices, indices = JS_UNDEFINED;
            if (context->DefinePropertyValue(object, JS_ATOM_indices,
                                       t, propertyFlags) < 0) {
                goto fail;
            }
        }
    }
    returnValue = object;
    object = JS_UNDEFINED;
fail:
    context->FreeAtom(groupName);
    context->FreeValue(indicesGroups);
    context->FreeValue(indices);
    context->FreeValue(stringValue);
    context->FreeValue(groups);
    context->FreeValue(object);
    context->Free(capture);
    return returnValue;
}

/* XXX: add group names support */
static JSValue jsRegexpReplace(JSContext *context, JSValueConst thisValue, JSValueConst argument,
                                 JSValueConst repValue)
{
    JSRegExp *re = jsGetRegexp(context, thisValue, TRUE);
    JSString *str;
    JSValue stringValue;
    uint8_t *reBytecode;
    int returnValue;
    uint8_t **capture, *stringBuffer;
    int captureCount, allocateCount, shift, reFlags;
    int nextSourcePosition, start, end;
    int64_t lastIndex;
    StringBuffer bS, *b = &bS;
    JSString *rp = JS_VALUE_GET_STRING(repValue);
    const char *groupNamePointer;
    BOOL fullUnicode;
    
    if (!re)
        return JS_EXCEPTION;
    reBytecode = re->bytecode->u.str8;
    groupNamePointer = lreGetGroupnames(reBytecode);
    if (groupNamePointer)
        return JS_UNDEFINED; /* group names are not supported yet */
    
    stringBufferInitialize(context, b, 0);

    capture = NULL;
    stringValue = context->ToString(argument);
    if (JS_IsException(stringValue))
        goto fail;
    str = JS_VALUE_GET_STRING(stringValue);
    reFlags = lreGetFlags(reBytecode);

    if (reFlags & LRE_FLAG_GLOBAL) {
        if (js_regexp_set_lastIndex(context, thisValue, 0))
            goto fail;
    }
    if ((reFlags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY)) == 0) {
        lastIndex = 0;
    } else {
        if (js_regexp_get_lastIndex(context, &lastIndex, thisValue))
            goto fail;
    }
    allocateCount = lreGetAllocateCount(reBytecode);
    if (allocateCount > 0) {
        capture = (uint8_t **)context->MallocArray(allocateCount, sizeof(capture[0]));
        if (!capture)
            goto fail;
    }
    captureCount = lreGetCaptureCount(reBytecode);
    fullUnicode = ((reFlags & (LRE_FLAG_UNICODE | LRE_FLAG_UNICODE_SETS)) != 0);
    shift = str->isWideChar;
    stringBuffer = str->u.str8;
    nextSourcePosition = 0;
    for (;;) {
        if (lastIndex > str->length) {
            returnValue = 0;
        } else {
            returnValue = lreExec(capture, reBytecode,
                           stringBuffer, lastIndex, str->length, shift, context);
        }
        if (returnValue != 1) {
            if (returnValue >= 0) {
                if (returnValue == 2 || (reFlags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY))) {
                    if (js_regexp_set_lastIndex(context, thisValue, 0) < 0)
                        goto fail;
                }
            } else {
                if (returnValue == LRE_RET_TIMEOUT) {
                    context->ThrowInterrupted();
                } else if (returnValue == LRE_RET_BAD_ARGS) {
                    context->ThrowInternalError("invalid regexp execution arguments");
                } else {
                    context->ThrowInternalError("out of memory in regexp execution");
                }
                goto fail;
            }
            break;
        }
        start = (capture[0] - stringBuffer) >> shift;
        end = (capture[1] - stringBuffer) >> shift;
        lastIndex = end;
        if (nextSourcePosition < start) {
            if (stringBufferConcat(b, str, nextSourcePosition, start))
                goto fail;
        }
        if (rp->length != 0) {
            if (js_string_GetSubstitution(context, b, JS_UNDEFINED, str, start,
                                          JS_UNDEFINED, JS_UNDEFINED, repValue,
                                          capture, captureCount)) {
                goto fail;
            }
        }
        nextSourcePosition = end;
        if (!(reFlags & LRE_FLAG_GLOBAL)) {
            if (reFlags & LRE_FLAG_STICKY) {
                if (js_regexp_set_lastIndex(context, thisValue, end) < 0)
                    goto fail;
            }
            break;
        }
        if (end == start) {
            end = stringAdvanceIndex(str, end, fullUnicode);
        }
        lastIndex = end;
    }
    if (stringBufferConcat(b, str, nextSourcePosition, str->length))
        goto fail;
    context->FreeValue(stringValue);
    context->Free(capture);
    return stringBufferEnd(b);
fail:
    context->FreeValue(stringValue);
    context->Free(capture);
    stringBufferFree(b);
    return JS_EXCEPTION;
}

static JSValue JS_RegExpExec(JSContext *context, JSValueConst r, JSValueConst s)
{
    JSValue method, returnValue;

    method = context->GetProperty(r, JS_ATOM_exec);
    if (JS_IsException(method))
        return method;
    if (JS_IsFunction(context, method)) {
        returnValue = JS_CallFree(context, method, r, 1, &s);
        if (JS_IsException(returnValue))
            return returnValue;
        if (!JS_IsObject(returnValue) && !JS_IsNull(returnValue)) {
            context->FreeValue(returnValue);
            return context->ThrowTypeError("RegExp exec method must return an object or null");
        }
        return returnValue;
    }
    context->FreeValue(method);
    return jsRegexpExec(context, r, 1, &s);
}

static JSValue jsRegexpTest(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues)
{
    JSValue value;
    BOOL returnValue;

    value = JS_RegExpExec(context, thisValue, argumentValues[0]);
    if (JS_IsException(value))
        return JS_EXCEPTION;
    returnValue = !JS_IsNull(value);
    context->FreeValue(value);
    return context->NewBool(returnValue);
}

static JSValue js_regexp_Symbol_match(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues)
{
    // [Symbol.match](str)
    JSValueConst rx = thisValue;
    JSValue A, S, flags, result, matchStr;
    int global, n, fullUnicode, isEmpty;
    JSString *p;

    if (!JS_IsObject(rx))
        return context->ThrowTypeErrorNotAnObject();

    A = JS_UNDEFINED;
    flags = JS_UNDEFINED;
    result = JS_UNDEFINED;
    matchStr = JS_UNDEFINED;
    S = context->ToString(argumentValues[0]);
    if (JS_IsException(S))
        goto exception;

    flags = context->GetProperty(rx, JS_ATOM_flags);
    if (JS_IsException(flags))
        goto exception;
    flags = JS_ToStringFree(context, flags);
    if (JS_IsException(flags))
        goto exception;
    p = JS_VALUE_GET_STRING(flags);

    global = (-1 != stringIndexofChar(p, 'g', 0));
    if (!global) {
        A = JS_RegExpExec(context, rx, S);
    } else {
        fullUnicode = (stringIndexofChar(p, 'u', 0) >= 0 ||
                       stringIndexofChar(p, 'v', 0) >= 0);

        if (context->SetProperty(rx, JS_ATOM_lastIndex, context->NewInt32(0)) < 0)
            goto exception;
        A = context->NewArray();
        if (JS_IsException(A))
            goto exception;
        n = 0;
        for(;;) {
            context->FreeValue(result);
            result = JS_RegExpExec(context, rx, S);
            if (JS_IsException(result))
                goto exception;
            if (JS_IsNull(result))
                break;
            matchStr = JS_ToStringFree(context, JS_GetPropertyInt64(context, result, 0));
            if (JS_IsException(matchStr))
                goto exception;
            isEmpty = JS_IsEmptyString(matchStr);
            if (JS_DefinePropertyValueInt64(context, A, n++, matchStr, JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                goto exception;
            if (isEmpty) {
                int64_t thisIndex, nextIndex;
                if (JS_ToLengthFree(context, &thisIndex,
                                    context->GetProperty(rx, JS_ATOM_lastIndex)) < 0)
                    goto exception;
                p = JS_VALUE_GET_STRING(S);
                nextIndex = stringAdvanceIndex(p, thisIndex, fullUnicode);
                if (context->SetProperty(rx, JS_ATOM_lastIndex, context->NewInt64(nextIndex)) < 0)
                    goto exception;
            }
        }
        if (n == 0) {
            context->FreeValue(A);
            A = JS_NULL;
        }
    }
    context->FreeValue(result);
    context->FreeValue(flags);
    context->FreeValue(S);
    return A;

exception:
    context->FreeValue(A);
    context->FreeValue(result);
    context->FreeValue(flags);
    context->FreeValue(S);
    return JS_EXCEPTION;
}

void jsRegexpStringIteratorFinalizer(JSRuntime *runtime, JSValue value)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSRegExpStringIteratorData *it = p->u.regexpStringIteratorData;
    if (it) {
        runtime->FreeValue(it->iteratingRegexp);
        runtime->FreeValue(it->iteratedString);
        runtime->Free(it);
    }
}

void jsRegexpStringIteratorMark(JSRuntime *runtime, JSValueConst value,
                                           JS_MarkFunc *markFunction)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSRegExpStringIteratorData *it = p->u.regexpStringIteratorData;
    if (it) {
        runtime->MarkValue(it->iteratingRegexp, markFunction);
        runtime->MarkValue(it->iteratedString, markFunction);
    }
}

static JSValue jsRegexpStringIteratorNext(JSContext *context,
                                              JSValueConst thisValue,
                                              int argumentCount, JSValueConst *argumentValues,
                                              BOOL *pdone, int magic)
{
    JSRegExpStringIteratorData *it;
    JSValueConst R, S;
    JSValue matchStr = JS_UNDEFINED, match = JS_UNDEFINED;
    JSString *stackPointer;

    it = (JSRegExpStringIteratorData *)context->GetOpaque2(thisValue, JS_CLASS_REGEXP_STRING_ITERATOR);
    if (!it)
        goto exception;
    if (it->done) {
        *pdone = TRUE;
        return JS_UNDEFINED;
    }
    R = it->iteratingRegexp;
    S = it->iteratedString;
    match = JS_RegExpExec(context, R, S);
    if (JS_IsException(match))
        goto exception;
    if (JS_IsNull(match)) {
        it->done = TRUE;
        *pdone = TRUE;
        return JS_UNDEFINED;
    } else if (it->global) {
        matchStr = JS_ToStringFree(context, JS_GetPropertyInt64(context, match, 0));
        if (JS_IsException(matchStr))
            goto exception;
        if (JS_IsEmptyString(matchStr)) {
            int64_t thisIndex, nextIndex;
            if (JS_ToLengthFree(context, &thisIndex,
                                context->GetProperty(R, JS_ATOM_lastIndex)) < 0)
                goto exception;
            stackPointer = JS_VALUE_GET_STRING(S);
            nextIndex = stringAdvanceIndex(stackPointer, thisIndex, it->unicode);
            if (context->SetProperty(R, JS_ATOM_lastIndex,
                               context->NewInt64(nextIndex)) < 0)
                goto exception;
        }
        context->FreeValue(matchStr);
    } else {
        it->done = TRUE;
    }
    *pdone = FALSE;
    return match;
 exception:
    context->FreeValue(match);
    context->FreeValue(matchStr);
    *pdone = FALSE;
    return JS_EXCEPTION;
}

static JSValue js_regexp_Symbol_matchAll(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues)
{
    // [Symbol.matchAll](str)
    JSValueConst R = thisValue;
    JSValue S, C, flags, matcher, iterator;
    JSValueConst arguments[2];
    JSString *strp;
    int64_t lastIndex;
    JSRegExpStringIteratorData *it;

    if (!JS_IsObject(R))
        return context->ThrowTypeErrorNotAnObject();

    C = JS_UNDEFINED;
    flags = JS_UNDEFINED;
    matcher = JS_UNDEFINED;
    iterator = JS_UNDEFINED;

    S = context->ToString(argumentValues[0]);
    if (JS_IsException(S))
        goto exception;
    C = JS_SpeciesConstructor(context, R, context->regexpConstructor);
    if (JS_IsException(C))
        goto exception;
    flags = JS_ToStringFree(context, context->GetProperty(R, JS_ATOM_flags));
    if (JS_IsException(flags))
        goto exception;
    arguments[0] = R;
    arguments[1] = flags;
    matcher = context->CallConstructor(C, 2, arguments);
    if (JS_IsException(matcher))
        goto exception;
    if (JS_ToLengthFree(context, &lastIndex,
                        context->GetProperty(R, JS_ATOM_lastIndex)))
        goto exception;
    if (context->SetProperty(matcher, JS_ATOM_lastIndex,
                       context->NewInt64(lastIndex)) < 0)
        goto exception;

    iterator = context->NewObjectClass(JS_CLASS_REGEXP_STRING_ITERATOR);
    if (JS_IsException(iterator))
        goto exception;
    it = (JSRegExpStringIteratorData *)context->Malloc(sizeof(*it));
    if (!it)
        goto exception;
    it->iteratingRegexp = matcher;
    it->iteratedString = S;
    strp = JS_VALUE_GET_STRING(flags);
    it->global = stringIndexofChar(strp, 'g', 0) >= 0;
    it->unicode = (stringIndexofChar(strp, 'u', 0) >= 0 ||
                   stringIndexofChar(strp, 'v', 0) >= 0);
    it->done = FALSE;
    JS_SetOpaque(iterator, it);

    context->FreeValue(C);
    context->FreeValue(flags);
    return iterator;
 exception:
    context->FreeValue(S);
    context->FreeValue(C);
    context->FreeValue(flags);
    context->FreeValue(matcher);
    context->FreeValue(iterator);
    return JS_EXCEPTION;
}

typedef struct ValueBuffer {
    JSContext *context;
    JSValue *array;
    JSValue def[4];
    int length;
    int size;
    int error_status;
} ValueBuffer;

static int valueBufferInitialize(JSContext *context, ValueBuffer *b)
{
    b->context = context;
    b->length = 0;
    b->error_status = 0;
    b->array = b->def;
    b->size = countof(b->def);
    return 0;
}

static void valueBufferFree(ValueBuffer *b)
{
    while (b->length > 0)
        b->context->FreeValue(b->array[--b->length]);
    if (b->array != b->def)
        b->context->Free(b->array);
    b->array = b->def;
    b->size = 4;
}

static int valueBufferAppend(ValueBuffer *b, JSValue value)
{
    if (b->error_status)
        return -1;
    if (jsExpandArrayStatic(b->context, &b->array, &b->size, b->length + 1, b->def)) {
        valueBufferFree(b);
        b->context->FreeValue(value);
        b->error_status = -1;
        return -1;
    }
    b->array[b->length++] = value;
    return 0;
}

/* find in 'p' or its prototypes */
static JSShapeProperty *findPropertyRegexp(JSProperty **ppr,
                                             JSObject *p, JSAtom atom)
{
    JSShapeProperty *shapeProperty;

    for(;;) {
        shapeProperty = findOwnProperty(ppr, p, atom);
        if (shapeProperty)
            return shapeProperty;
        p = p->shape->prototype;
        if (!p)
            return NULL;
        if (p->isExotic)
            return NULL;
    }
}

static BOOL checkRegexpGetter(JSContext *context,
                                JSObject *p, JSAtom atom,
                                JSCFunction *func, int magic)
{
    JSProperty *propertySlot;
    JSShapeProperty *shapeProperty;

    shapeProperty = findPropertyRegexp(&propertySlot, p, atom);
    if (!shapeProperty)
        return FALSE;
    if ((shapeProperty->flags & JS_PROP_TMASK) != JS_PROP_GETSET)
        return FALSE;
    if (!propertySlot->u.getset->getter)
        return FALSE;
    return JS_IsCFunction(context, JS_MKPTR(JS_TAG_OBJECT, propertySlot->u.getset->getter),
                          func, magic);
}

static BOOL jsIsStandardRegexp(JSContext *context, JSValueConst object)
{
    JSObject *p;
    JSProperty *propertySlot;
    JSShapeProperty *shapeProperty;
    JSCFunctionType ft;
    
    if (object.tag() != JS_TAG_OBJECT)
        return FALSE;
    p = JS_VALUE_GET_OBJ(object);
    if (p->class_id != JS_CLASS_REGEXP)
        return FALSE;
    /* check that the lastIndex is a number (no side effect while getting it) */
    shapeProperty = findOwnProperty(&propertySlot, p, JS_ATOM_lastIndex);
    if (!shapeProperty)
        return FALSE;
    if (!JS_IsNumber(propertySlot->u.value))
        return FALSE;

    /* check the 'exec' method. */
    shapeProperty = findPropertyRegexp(&propertySlot, p, JS_ATOM_exec);
    if (!shapeProperty)
        return FALSE;
    if ((shapeProperty->flags & JS_PROP_TMASK) != JS_PROP_NORMAL)
        return FALSE;
    if (!JS_IsCFunction(context, propertySlot->u.value, jsRegexpExec, 0))
        return FALSE;
    /* check the flag getters */
    ft.getter = jsRegexpGetFlags;
    if (!checkRegexpGetter(context, p, JS_ATOM_flags, ft.generic, 0))
        return FALSE;
    ft.getter_magic = jsRegexpGetFlag;
    if (!checkRegexpGetter(context, p, JS_ATOM_global, ft.generic, LRE_FLAG_GLOBAL))
        return FALSE;
    if (!checkRegexpGetter(context, p, JS_ATOM_unicode, ft.generic, LRE_FLAG_UNICODE))
        return FALSE;
    /* XXX: need to check all accessors, need a faster way.  */
    return TRUE;
}

static JSValue js_regexp_Symbol_replace(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues)
{
    // [Symbol.replace](str, rep)
    JSValueConst rx = thisValue, rep = argumentValues[1];
    JSValueConst arguments[6];
    JSValue flags, str, repValue, matched, tab, repString, namedCaptures, result;
    JSString *p, *stackPointer;
    StringBuffer bS, *b = &bS;
    ValueBuffer vB, *results = &vB;
    int nextSourcePosition, j, functionalReplace, isGlobal, fullUnicode;
    int64_t nCaptures, n, position;

    if (!JS_IsObject(rx))
        return context->ThrowTypeErrorNotAnObject();

    stringBufferInitialize(context, b, 0);
    valueBufferInitialize(context, results);

    repValue = JS_UNDEFINED;
    matched = JS_UNDEFINED;
    tab = JS_UNDEFINED;
    flags = JS_UNDEFINED;
    repString = JS_UNDEFINED;
    namedCaptures = JS_UNDEFINED;

    str = context->ToString(argumentValues[0]);
    if (JS_IsException(str))
        goto exception;

    stackPointer = JS_VALUE_GET_STRING(str);
    functionalReplace = JS_IsFunction(context, rep);
    if (!functionalReplace) {
        repValue = context->ToString(rep);
        if (JS_IsException(repValue))
            goto exception;
    }

    if (!functionalReplace && jsIsStandardRegexp(context, rx)) {
        /* use faster version for simple cases */
        result = jsRegexpReplace(context, rx, str, repValue);
        if (!JS_IsUndefined(result))
            goto done;
    }
    
    flags = context->GetProperty(rx, JS_ATOM_flags);
    if (JS_IsException(flags))
        goto exception;
    flags = JS_ToStringFree(context, flags);
    if (JS_IsException(flags))
        goto exception;
    p = JS_VALUE_GET_STRING(flags);

    fullUnicode = 0;
    isGlobal = (-1 != stringIndexofChar(p, 'g', 0));
    if (isGlobal) {
        fullUnicode = (stringIndexofChar(p, 'u', 0) >= 0 ||
                       stringIndexofChar(p, 'v', 0) >= 0);
        if (context->SetProperty(rx, JS_ATOM_lastIndex, context->NewInt32(0)) < 0)
            goto exception;
    }

    for(;;) {
        JSValue execResult;
        execResult = JS_RegExpExec(context, rx, str);
        if (JS_IsException(execResult))
            goto exception;
        if (JS_IsNull(execResult))
            break;
        if (valueBufferAppend(results, execResult) < 0)
            goto exception;
        if (!isGlobal)
            break;
        context->FreeValue(matched);
        matched = JS_ToStringFree(context, JS_GetPropertyInt64(context, execResult, 0));
        if (JS_IsException(matched))
            goto exception;
        if (JS_IsEmptyString(matched)) {
            /* always advance of at least one char */
            int64_t thisIndex, nextIndex;
            if (JS_ToLengthFree(context, &thisIndex, context->GetProperty(rx, JS_ATOM_lastIndex)) < 0)
                goto exception;
            nextIndex = stringAdvanceIndex(stackPointer, thisIndex, fullUnicode);
            if (context->SetProperty(rx, JS_ATOM_lastIndex, context->NewInt64(nextIndex)) < 0)
                goto exception;
        }
    }
    nextSourcePosition = 0;
    for(j = 0; j < results->length; j++) {
        JSValueConst execResult;
        execResult = results->array[j];
        if (jsGetLength64(context, &nCaptures, execResult) < 0)
            goto exception;
        context->FreeValue(matched);
        matched = JS_ToStringFree(context, JS_GetPropertyInt64(context, execResult, 0));
        if (JS_IsException(matched))
            goto exception;
        if (JS_ToLengthFree(context, &position, context->GetProperty(execResult, JS_ATOM_index)))
            goto exception;
        if (position > stackPointer->length)
            position = stackPointer->length;
        else if (position < 0)
            position = 0;
        /* ignore substition if going backward (can happen
           with custom regexp object) */
        context->FreeValue(tab);
        tab = context->NewArray();
        if (JS_IsException(tab))
            goto exception;
        if (JS_DefinePropertyValueInt64(context, tab, 0, context->DupValue(matched),
                                        JS_PROP_C_W_E | JS_PROP_THROW) < 0)
            goto exception;
        for(n = 1; n < nCaptures; n++) {
            JSValue capN;
            capN = JS_GetPropertyInt64(context, execResult, n);
            if (JS_IsException(capN))
                goto exception;
            if (!JS_IsUndefined(capN)) {
                capN = JS_ToStringFree(context, capN);
                if (JS_IsException(capN))
                    goto exception;
            }
            if (JS_DefinePropertyValueInt64(context, tab, n, capN,
                                            JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                goto exception;
        }
        context->FreeValue(namedCaptures);
        namedCaptures = context->GetProperty(execResult, JS_ATOM_groups);
        if (JS_IsException(namedCaptures))
            goto exception;
        if (functionalReplace) {
            if (JS_DefinePropertyValueInt64(context, tab, n++, context->NewInt32(position), JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                goto exception;
            if (JS_DefinePropertyValueInt64(context, tab, n++, context->DupValue(str), JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                goto exception;
            if (!JS_IsUndefined(namedCaptures)) {
                if (JS_DefinePropertyValueInt64(context, tab, n++, context->DupValue(namedCaptures), JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                    goto exception;
            }
            arguments[0] = JS_UNDEFINED;
            arguments[1] = tab;
            context->FreeValue(repString);
            repString = JS_ToStringFree(context, jsFunctionApply(context, rep, 2, arguments, 0));
        } else {
            JSValue namedCaptures1;
            StringBuffer b1S, *b1 = &b1S;
            int returnValue;
            
            if (!JS_IsUndefined(namedCaptures)) {
                namedCaptures1 = context->ToObject(namedCaptures);
                if (JS_IsException(namedCaptures1))
                    goto exception;
            } else {
                namedCaptures1 = JS_UNDEFINED;
            }
            context->FreeValue(repString);
            
            stringBufferInitialize(context, b1, 0);
            returnValue = js_string_GetSubstitution(context, b1, matched, stackPointer, position,
                                            tab, namedCaptures1, repValue,
                                            NULL, 0);
            repString = stringBufferEnd(b1);
            context->FreeValue(namedCaptures1);
            if (returnValue)
                goto exception;
        }
        if (JS_IsException(repString))
            goto exception;
        if (position >= nextSourcePosition) {
            stringBufferConcat(b, stackPointer, nextSourcePosition, position);
            stringBufferConcatValue(b, repString);
            nextSourcePosition = position + JS_VALUE_GET_STRING(matched)->length;
        }
    }
    stringBufferConcat(b, stackPointer, nextSourcePosition, stackPointer->length);
    result = stringBufferEnd(b);
    goto done1;

exception:
    result = JS_EXCEPTION;
done:
    stringBufferFree(b);
done1:
    valueBufferFree(results);
    context->FreeValue(repValue);
    context->FreeValue(matched);
    context->FreeValue(flags);
    context->FreeValue(tab);
    context->FreeValue(repString);
    context->FreeValue(namedCaptures);
    context->FreeValue(str);
    return result;
}

static JSValue js_regexp_Symbol_search(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst rx = thisValue;
    JSValue str, previousLastIndex, currentLastIndex, result, index;

    if (!JS_IsObject(rx))
        return context->ThrowTypeErrorNotAnObject();

    result = JS_UNDEFINED;
    currentLastIndex = JS_UNDEFINED;
    previousLastIndex = JS_UNDEFINED;
    str = context->ToString(argumentValues[0]);
    if (JS_IsException(str))
        goto exception;

    previousLastIndex = context->GetProperty(rx, JS_ATOM_lastIndex);
    if (JS_IsException(previousLastIndex))
        goto exception;

    if (!jsSameValue(context, previousLastIndex, context->NewInt32(0))) {
        if (context->SetProperty(rx, JS_ATOM_lastIndex, context->NewInt32(0)) < 0) {
            goto exception;
        }
    }
    result = JS_RegExpExec(context, rx, str);
    if (JS_IsException(result))
        goto exception;
    currentLastIndex = context->GetProperty(rx, JS_ATOM_lastIndex);
    if (JS_IsException(currentLastIndex))
        goto exception;
    if (jsSameValue(context, currentLastIndex, previousLastIndex)) {
        context->FreeValue(previousLastIndex);
    } else {
        if (context->SetProperty(rx, JS_ATOM_lastIndex, previousLastIndex) < 0) {
            previousLastIndex = JS_UNDEFINED;
            goto exception;
        }
    }
    context->FreeValue(str);
    context->FreeValue(currentLastIndex);

    if (JS_IsNull(result)) {
        return context->NewInt32(-1);
    } else {
        index = context->GetProperty(result, JS_ATOM_index);
        context->FreeValue(result);
        return index;
    }

exception:
    context->FreeValue(result);
    context->FreeValue(str);
    context->FreeValue(currentLastIndex);
    context->FreeValue(previousLastIndex);
    return JS_EXCEPTION;
}

static JSValue js_regexp_Symbol_split(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    // [Symbol.split](str, limit)
    JSValueConst rx = thisValue;
    JSValueConst arguments[2];
    JSValue str, constructor, splitter, A, flags, z, sub;
    JSString *strp;
    uint32_t lim, size, p, q;
    int unicodeMatching;
    int64_t lengthA, e, numberOfCaptures, i;

    if (!JS_IsObject(rx))
        return context->ThrowTypeErrorNotAnObject();

    constructor = JS_UNDEFINED;
    splitter = JS_UNDEFINED;
    A = JS_UNDEFINED;
    flags = JS_UNDEFINED;
    z = JS_UNDEFINED;
    str = context->ToString(argumentValues[0]);
    if (JS_IsException(str))
        goto exception;
    constructor = JS_SpeciesConstructor(context, rx, context->regexpConstructor);
    if (JS_IsException(constructor))
        goto exception;
    flags = JS_ToStringFree(context, context->GetProperty(rx, JS_ATOM_flags));
    if (JS_IsException(flags))
        goto exception;
    strp = JS_VALUE_GET_STRING(flags);
    unicodeMatching = (stringIndexofChar(strp, 'u', 0) >= 0 ||
                       stringIndexofChar(strp, 'v', 0) >= 0);
    if (stringIndexofChar(strp, 'y', 0) < 0) {
        flags = JS_ConcatString3(context, CSTR(""), flags, CSTR("y"));
        if (JS_IsException(flags))
            goto exception;
    }
    arguments[0] = rx;
    arguments[1] = flags;
    splitter = context->CallConstructor(constructor, 2, arguments);
    if (JS_IsException(splitter))
        goto exception;
    A = context->NewArray();
    if (JS_IsException(A))
        goto exception;
    lengthA = 0;
    if (JS_IsUndefined(argumentValues[1])) {
        lim = 0xffffffff;
    } else {
        if (context->ToUint32(&lim, argumentValues[1]) < 0)
            goto exception;
        if (lim == 0)
            goto done;
    }
    strp = JS_VALUE_GET_STRING(str);
    p = q = 0;
    size = strp->length;
    if (size == 0) {
        z = JS_RegExpExec(context, splitter, str);
        if (JS_IsException(z))
            goto exception;
        if (JS_IsNull(z))
            goto addTail;
        goto done;
    }
    while (q < size) {
        if (context->SetProperty(splitter, JS_ATOM_lastIndex, context->NewInt32(q)) < 0)
            goto exception;
        context->FreeValue(z);
        z = JS_RegExpExec(context, splitter, str);
        if (JS_IsException(z))
            goto exception;
        if (JS_IsNull(z)) {
            q = stringAdvanceIndex(strp, q, unicodeMatching);
        } else {
            if (JS_ToLengthFree(context, &e, context->GetProperty(splitter, JS_ATOM_lastIndex)))
                goto exception;
            if (e > size)
                e = size;
            if (e == p) {
                q = stringAdvanceIndex(strp, q, unicodeMatching);
            } else {
                sub = jsSubtractString(context, strp, p, q);
                if (JS_IsException(sub))
                    goto exception;
                if (JS_DefinePropertyValueInt64(context, A, lengthA++, sub,
                                                JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                    goto exception;
                if (lengthA == lim)
                    goto done;
                p = e;
                if (jsGetLength64(context, &numberOfCaptures, z))
                    goto exception;
                for(i = 1; i < numberOfCaptures; i++) {
                    sub = JS_GetPropertyInt64(context, z, i);
                    if (JS_IsException(sub))
                        goto exception;
                    if (JS_DefinePropertyValueInt64(context, A, lengthA++, sub, JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                        goto exception;
                    if (lengthA == lim)
                        goto done;
                }
                q = p;
            }
        }
    }
addTail:
    if (p > size)
        p = size;
    sub = jsSubtractString(context, strp, p, size);
    if (JS_IsException(sub))
        goto exception;
    if (JS_DefinePropertyValueInt64(context, A, lengthA++, sub, JS_PROP_C_W_E | JS_PROP_THROW) < 0)
        goto exception;
    goto done;
exception:
    context->FreeValue(A);
    A = JS_EXCEPTION;
done:
    context->FreeValue(str);
    context->FreeValue(constructor);
    context->FreeValue(splitter);
    context->FreeValue(flags);
    context->FreeValue(z);
    return A;
}

static const JSCFunctionListEntry jsRegexpFunctions[] = {
    JS_CFUNC_DEF("escape", 1, jsRegexpEscape ),
    JS_CGETSET_DEF("[Symbol.species]", jsGetThis, NULL ),
};

static const JSCFunctionListEntry jsRegexpPrototypeFunctions[] = {
    JS_CGETSET_DEF("flags", jsRegexpGetFlags, NULL ),
    JS_CGETSET_DEF("source", jsRegexpGetSource, NULL ),
    JS_CGETSET_MAGIC_DEF("global", jsRegexpGetFlag, NULL, LRE_FLAG_GLOBAL ),
    JS_CGETSET_MAGIC_DEF("ignoreCase", jsRegexpGetFlag, NULL, LRE_FLAG_IGNORECASE ),
    JS_CGETSET_MAGIC_DEF("multiline", jsRegexpGetFlag, NULL, LRE_FLAG_MULTILINE ),
    JS_CGETSET_MAGIC_DEF("dotAll", jsRegexpGetFlag, NULL, LRE_FLAG_DOTALL ),
    JS_CGETSET_MAGIC_DEF("unicode", jsRegexpGetFlag, NULL, LRE_FLAG_UNICODE ),
    JS_CGETSET_MAGIC_DEF("unicodeSets", jsRegexpGetFlag, NULL, LRE_FLAG_UNICODE_SETS ),
    JS_CGETSET_MAGIC_DEF("sticky", jsRegexpGetFlag, NULL, LRE_FLAG_STICKY ),
    JS_CGETSET_MAGIC_DEF("hasIndices", jsRegexpGetFlag, NULL, LRE_FLAG_INDICES ),
    JS_CFUNC_DEF("exec", 1, jsRegexpExec ),
    JS_CFUNC_DEF("compile", 2, jsRegexpCompile ),
    JS_CFUNC_DEF("test", 1, jsRegexpTest ),
    JS_CFUNC_DEF("toString", 0, js_regexp_toString ),
    JS_CFUNC_DEF("[Symbol.replace]", 2, js_regexp_Symbol_replace ),
    JS_CFUNC_DEF("[Symbol.match]", 1, js_regexp_Symbol_match ),
    JS_CFUNC_DEF("[Symbol.matchAll]", 1, js_regexp_Symbol_matchAll ),
    JS_CFUNC_DEF("[Symbol.search]", 1, js_regexp_Symbol_search ),
    JS_CFUNC_DEF("[Symbol.split]", 2, js_regexp_Symbol_split ),
};

static const JSCFunctionListEntry jsRegexpStringIteratorPrototypeFunctions[] = {
    JS_ITERATOR_NEXT_DEF("next", 0, jsRegexpStringIteratorNext, 0 ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "RegExp String Iterator", JS_PROP_CONFIGURABLE ),
};

void JSContext::AddIntrinsicRegExpCompiler()
{
    JSContext *context = this;
    context->compileRegexp = jsCompileRegexp;
}

int JSContext::AddIntrinsicRegExp()
{
    JSContext *context = this;
    JSValue object;

    context->AddIntrinsicRegExpCompiler();

    object = context->NewCConstructor(JS_CLASS_REGEXP, CSTR("RegExp"),
                                    jsRegexpConstructor, 2, JS_CFUNC_constructor_or_func, 0,
                                    JS_UNDEFINED,
                                    jsRegexpFunctions, countof(jsRegexpFunctions),
                                    jsRegexpPrototypeFunctions, countof(jsRegexpPrototypeFunctions),
                                    0);
    if (JS_IsException(object))
        return -1;
    context->regexpConstructor = object;
    
    context->classPrototype[JS_CLASS_REGEXP_STRING_ITERATOR] =
        JS_NewObjectProtoList(context, context->classPrototype[JS_CLASS_ITERATOR],
                              jsRegexpStringIteratorPrototypeFunctions,
                              countof(jsRegexpStringIteratorPrototypeFunctions));
    if (JS_IsException(context->classPrototype[JS_CLASS_REGEXP_STRING_ITERATOR]))
        return -1;

    context->regexpShape = jsNewShape2(context, getPrototypeObject(context->classPrototype[JS_CLASS_REGEXP]),
                                     JS_PROP_INITIAL_HASH_SIZE, 1);
    if (!context->regexpShape)
        return -1;
    if (addShapeProperty(context, &context->regexpShape, NULL,
                           JS_ATOM_lastIndex, JS_PROP_WRITABLE))
        return -1;

    context->regexpResultShape = jsNewShape2(context, getPrototypeObject(context->classPrototype[JS_CLASS_ARRAY]),
                                     JS_PROP_INITIAL_HASH_SIZE, 4);
    if (!context->regexpResultShape)
        return -1;
    if (addShapeProperty(context, &context->regexpResultShape, NULL,
                           JS_ATOM_length, JS_PROP_WRITABLE | JS_PROP_LENGTH))
        return -1;
    if (addShapeProperty(context, &context->regexpResultShape, NULL,
                           JS_ATOM_index, JS_PROP_C_W_E))
        return -1;
    if (addShapeProperty(context, &context->regexpResultShape, NULL,
                           JS_ATOM_input, JS_PROP_C_W_E))
        return -1;
    if (addShapeProperty(context, &context->regexpResultShape, NULL,
                           JS_ATOM_groups, JS_PROP_C_W_E))
        return -1;

    return 0;
}
