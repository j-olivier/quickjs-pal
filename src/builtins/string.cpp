/*
 * QuickJS Javascript Engine
 *
 * String
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* String */

static int jsStringGetOwnProperty(JSContext *context,
                                      JSPropertyDescriptor *descriptor,
                                      JSValueConst object, JSAtom property)
{
    JSObject *p;
    JSString *p1;
    uint32_t index, ch;

    /* This is a class exotic method: obj class_id is JS_CLASS_STRING */
    if (__JS_AtomIsTaggedInt(property)) {
        p = JS_VALUE_GET_OBJ(object);
        if (p->u.objectData.tag() == JS_TAG_STRING) {
            p1 = JS_VALUE_GET_STRING(p->u.objectData);
            index = __JS_AtomToUInt32(property);
            if (index < p1->length) {
                if (descriptor) {
                    ch = stringGet(p1, index);
                    descriptor->flags = JS_PROP_ENUMERABLE;
                    descriptor->value = jsNewStringChar(context, ch);
                    descriptor->getter = JS_UNDEFINED;
                    descriptor->setter = JS_UNDEFINED;
                }
                return TRUE;
            }
        }
    }
    return FALSE;
}

static int jsStringDefineOwnProperty(JSContext *context,
                                         JSValueConst this_obj,
                                         JSAtom property, JSValueConst value,
                                         JSValueConst getter,
                                         JSValueConst setter, int flags)
{
    uint32_t index;
    JSObject *p;
    JSString *p1, *p2;

    if (__JS_AtomIsTaggedInt(property)) {
        index = __JS_AtomToUInt32(property);
        p = JS_VALUE_GET_OBJ(this_obj);
        if (p->u.objectData.tag() != JS_TAG_STRING)
            goto def;
        p1 = JS_VALUE_GET_STRING(p->u.objectData);
        if (index >= p1->length)
            goto def;
        if (!checkDefinePropertyFlags(JS_PROP_ENUMERABLE, flags))
            goto fail;
        /* check that the same value is configured */
        if (flags & JS_PROP_HAS_VALUE) {
            if (value.tag() != JS_TAG_STRING)
                goto fail;
            p2 = JS_VALUE_GET_STRING(value);
            if (p2->length != 1)
                goto fail;
            if (stringGet(p1, index) != stringGet(p2, 0)) {
            fail:
                return context->ThrowTypeErrorOrFalse(flags, "property is not configurable");
            }
        }
        return TRUE;
    } else {
    def:
        return context->DefineProperty(this_obj, property, value, getter, setter,
                                 flags | JS_PROP_NO_EXOTIC);
    }
}

static int jsStringDeleteProperty(JSContext *context,
                                     JSValueConst object, JSAtom property)
{
    uint32_t index;

    if (__JS_AtomIsTaggedInt(property)) {
        index = __JS_AtomToUInt32(property);
        if (index < jsStringObjectGetLength(context, object)) {
            return FALSE;
        }
    }
    return TRUE;
}

const JSClassExoticMethods jsStringExoticMethods = {
    .getOwnProperty = jsStringGetOwnProperty,
    .deleteProperty = jsStringDeleteProperty,
    .defineOwnProperty = jsStringDefineOwnProperty,
};

JSValue jsStringConstructor(JSContext *context, JSValueConst new_target,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSValue value, object;
    if (argumentCount == 0) {
        value = context->AtomToString(JS_ATOM_empty_string);
    } else {
        if (JS_IsUndefined(new_target) && JS_IsSymbol(argumentValues[0])) {
            JSAtomStruct *p = (JSAtomStruct *)argumentValues[0].asPointer();
            value = JS_ConcatString3(context, CSTR("Symbol("), context->AtomToString(context->runtime->GetAtomIndex(p)), CSTR(")"));
        } else {
            value = context->ToString(argumentValues[0]);
        }
        if (JS_IsException(value))
            return value;
    }
    if (!JS_IsUndefined(new_target)) {
        JSString *p1 = JS_VALUE_GET_STRING(value);

        object = context->CreateFromConstructor(new_target, JS_CLASS_STRING);
        if (JS_IsException(object)) {
            context->FreeValue(value);
        } else {
            JS_SetObjectData(context, object, value);
            if (context->DefinePropertyValue(object, JS_ATOM_length, context->NewInt32(p1->length), 0) < 0) {
                context->FreeValue(object);
                return JS_EXCEPTION;
            }
        }
        return object;
    } else {
        return value;
    }
}

static JSValue js_thisStringValue(JSContext *context, JSValueConst thisValue)
{
    if (thisValue.tag() == JS_TAG_STRING ||
        thisValue.tag() == JS_TAG_STRING_ROPE)
        return context->DupValue(thisValue);

    if (thisValue.tag() == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(thisValue);
        if (p->class_id == JS_CLASS_STRING) {
            if (p->u.objectData.tag() == JS_TAG_STRING)
                return context->DupValue(p->u.objectData);
        }
    }
    return context->ThrowTypeError("not a string");
}

static JSValue js_string_fromCharCode(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues)
{
    int i;
    StringBuffer bS, *b = &bS;

    stringBufferInitialize(context, b, argumentCount);

    for(i = 0; i < argumentCount; i++) {
        int32_t c;
        if (context->ToInt32(&c, argumentValues[i]) || stringBufferPutc16(b, c & 0xffff)) {
            stringBufferFree(b);
            return JS_EXCEPTION;
        }
    }
    return stringBufferEnd(b);
}

static JSValue js_string_fromCodePoint(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    double d;
    int i, c;
    StringBuffer bS, *b = &bS;

    /* XXX: could pre-compute string length if all arguments are JS_TAG_INT */

    if (stringBufferInitialize(context, b, argumentCount))
        goto fail;
    for(i = 0; i < argumentCount; i++) {
        if (argumentValues[i].tag() == JS_TAG_INT) {
            c = argumentValues[i].as_int();
            if (c < 0 || c > 0x10ffff)
                goto range_error;
        } else {
            if (context->ToFloat64(&d, argumentValues[i]))
                goto fail;
            if (isnan(d) || d < 0 || d > 0x10ffff || (c = (int)d) != d)
                goto range_error;
        }
        if (stringBufferPutc(b, c))
            goto fail;
    }
    return stringBufferEnd(b);

 range_error:
    context->ThrowRangeError("invalid code point");
 fail:
    stringBufferFree(b);
    return JS_EXCEPTION;
}

static JSValue jsStringRaw(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    // raw(temp,...a)
    JSValue cooked, value, raw;
    StringBuffer bS, *b = &bS;
    int64_t i, n;

    stringBufferInitialize(context, b, 0);
    raw = JS_UNDEFINED;
    cooked = context->ToObject(argumentValues[0]);
    if (JS_IsException(cooked))
        goto exception;
    raw = JS_ToObjectFree(context, context->GetProperty(cooked, JS_ATOM_raw));
    if (JS_IsException(raw))
        goto exception;
    if (jsGetLength64(context, &n, raw) < 0)
        goto exception;

    for (i = 0; i < n; i++) {
        value = JS_ToStringFree(context, JS_GetPropertyInt64(context, raw, i));
        if (JS_IsException(value))
            goto exception;
        stringBufferConcatValueFree(b, value);
        if (i < n - 1 && i + 1 < argumentCount) {
            if (stringBufferConcatValue(b, argumentValues[i + 1]))
                goto exception;
        }
    }
    context->FreeValue(cooked);
    context->FreeValue(raw);
    return stringBufferEnd(b);

exception:
    context->FreeValue(cooked);
    context->FreeValue(raw);
    stringBufferFree(b);
    return JS_EXCEPTION;
}

/* only used in test262 */
JSValue js_string_codePointRange(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    uint32_t start, end, i, n;
    StringBuffer bS, *b = &bS;

    if (context->ToUint32(&start, argumentValues[0]) ||
        context->ToUint32(&end, argumentValues[1]))
        return JS_EXCEPTION;
    end = minimumUint32(end, 0x10ffff + 1);

    if (start > end) {
        start = end;
    }
    n = end - start;
    if (end > 0x10000) {
        n += end - maximumUint32(start, 0x10000);
    }
    if (stringBufferInit2(context, b, n, end >= 0x100))
        return JS_EXCEPTION;
    for(i = start; i < end; i++) {
        stringBufferPutc(b, i);
    }
    return stringBufferEnd(b);
}

#if 0
static JSValue js_string___isSpace(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    int c;
    if (context->ToInt32(&c, argumentValues[0]))
        return JS_EXCEPTION;
    return context->NewBool(lreIsSpace(c));
}
#endif

static JSValue js_string_charCodeAt(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSValue value, returnValue;
    JSString *p;
    int index, c;

    value = JS_ToStringCheckObject(context, thisValue);
    if (JS_IsException(value))
        return value;
    p = JS_VALUE_GET_STRING(value);
    if (context->ToInt32Sat(&index, argumentValues[0])) {
        context->FreeValue(value);
        return JS_EXCEPTION;
    }
    if (index < 0 || index >= p->length) {
        returnValue = JS_NAN;
    } else {
        c = stringGet(p, index);
        returnValue = context->NewInt32(c);
    }
    context->FreeValue(value);
    return returnValue;
}

static JSValue js_string_charAt(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues, int isAt)
{
    JSValue value, returnValue;
    JSString *p;
    int index, c;

    value = JS_ToStringCheckObject(context, thisValue);
    if (JS_IsException(value))
        return value;
    p = JS_VALUE_GET_STRING(value);
    if (context->ToInt32Sat(&index, argumentValues[0])) {
        context->FreeValue(value);
        return JS_EXCEPTION;
    }
    if (index < 0 && isAt)
        index += p->length;
    if (index < 0 || index >= p->length) {
        if (isAt)
            returnValue = JS_UNDEFINED;
        else
            returnValue = context->AtomToString(JS_ATOM_empty_string);
    } else {
        c = stringGet(p, index);
        returnValue = jsNewStringChar(context, c);
    }
    context->FreeValue(value);
    return returnValue;
}

static JSValue js_string_codePointAt(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSValue value, returnValue;
    JSString *p;
    int index, c;

    value = JS_ToStringCheckObject(context, thisValue);
    if (JS_IsException(value))
        return value;
    p = JS_VALUE_GET_STRING(value);
    if (context->ToInt32Sat(&index, argumentValues[0])) {
        context->FreeValue(value);
        return JS_EXCEPTION;
    }
    if (index < 0 || index >= p->length) {
        returnValue = JS_UNDEFINED;
    } else {
        c = stringGetc(p, &index);
        returnValue = context->NewInt32(c);
    }
    context->FreeValue(value);
    return returnValue;
}

static JSValue jsStringConcat(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    StringBuffer bS, *b = &bS;
    JSValue r;
    int i;

    stringBufferInitialize(context, b, 0);
    r = JS_ToStringCheckObject(context, thisValue);
    if (stringBufferConcatValueFree(b, r))
        goto fail;
    for (i = 0; i < argumentCount; i++) {
        if (stringBufferConcatValue(b, argumentValues[i]))
            goto fail;
    }
    return stringBufferEnd(b);
 fail:
    stringBufferFree(b);
    return JS_EXCEPTION;
}

static int stringCompare(JSString *p1, JSString *p2, int x1, int x2, int length)
{
    int i, c1, c2;
    for (i = 0; i < length; i++) {
        if ((c1 = stringGet(p1, x1 + i)) != (c2 = stringGet(p2, x2 + i)))
            return c1 - c2;
    }
    return 0;
}

int stringIndexofChar(JSString *p, int c, int from)
{
    /* assuming 0 <= from <= p->len */
    int i, length = p->length;
    if (p->isWideChar) {
        for (i = from; i < length; i++) {
            if (p->u.str16[i] == c)
                return i;
        }
    } else {
        if ((c & ~0xff) == 0) {
            for (i = from; i < length; i++) {
                if (p->u.str8[i] == (uint8_t)c)
                    return i;
            }
        }
    }
    return -1;
}

static int stringIndexof(JSString *p1, JSString *p2, int from)
{
    /* assuming 0 <= from <= p1->len */
    int c, i, j, len1 = p1->length, len2 = p2->length;
    if (len2 == 0)
        return from;
    for (i = from, c = stringGet(p2, 0); i + len2 <= len1; i = j + 1) {
        j = stringIndexofChar(p1, c, i);
        if (j < 0 || j + len2 > len1)
            break;
        if (!stringCompare(p1, p2, j + 1, 1, len2 - 1))
            return j;
    }
    return -1;
}

int64_t stringAdvanceIndex(JSString *p, int64_t index, BOOL unicode)
{
    if (!unicode || index >= p->length || !p->isWideChar) {
        index++;
    } else {
        int index32 = (int)index;
        stringGetc(p, &index32);
        index = index32;
    }
    return index;
}

/* return the position of the first invalid character in the string or
   -1 if none */
int jsStringFindInvalidCodepoint(JSString *p)
{
    int i;
    if (!p->isWideChar)
        return -1;
    for(i = 0; i < p->length; i++) {
        uint32_t c = p->u.str16[i];
        if (isSurrogate(c)) {
            if (isHiSurrogate(c) && (i + 1) < p->length
            &&  isLoSurrogate(p->u.str16[i + 1])) {
                i++;
            } else {
                return i;
            }
        }
    }
    return -1;
}

static JSValue js_string_isWellFormed(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues)
{
    JSValue str;
    JSString *p;
    BOOL returnValue;

    str = JS_ToStringCheckObject(context, thisValue);
    if (JS_IsException(str))
        return JS_EXCEPTION;
    p = JS_VALUE_GET_STRING(str);
    returnValue = (jsStringFindInvalidCodepoint(p) < 0);
    context->FreeValue(str);
    return context->NewBool(returnValue);
}

static JSValue js_string_toWellFormed(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues)
{
    JSValue str, returnValue;
    JSString *p;
    int i;

    str = JS_ToStringCheckObject(context, thisValue);
    if (JS_IsException(str))
        return JS_EXCEPTION;

    p = JS_VALUE_GET_STRING(str);
    /* avoid reallocating the string if it is well-formed */
    i = jsStringFindInvalidCodepoint(p);
    if (i < 0)
        return str;

    returnValue = jsNewString16Length(context, p->u.str16, p->length);
    context->FreeValue(str);
    if (JS_IsException(returnValue))
        return JS_EXCEPTION;

    p = JS_VALUE_GET_STRING(returnValue);
    for (; i < p->length; i++) {
        uint32_t c = p->u.str16[i];
        if (isSurrogate(c)) {
            if (isHiSurrogate(c) && (i + 1) < p->length
            &&  isLoSurrogate(p->u.str16[i + 1])) {
                i++;
            } else {
                p->u.str16[i] = 0xFFFD;
            }
        }
    }
    return returnValue;
}

static JSValue js_string_indexOf(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues, int lastIndexOf)
{
    JSValue str, v;
    int i, length, vLength, position, start, stop, returnValue, inc;
    JSString *p;
    JSString *p1;

    str = JS_ToStringCheckObject(context, thisValue);
    if (JS_IsException(str))
        return str;
    v = context->ToString(argumentValues[0]);
    if (JS_IsException(v))
        goto fail;
    p = JS_VALUE_GET_STRING(str);
    p1 = JS_VALUE_GET_STRING(v);
    length = p->length;
    vLength = p1->length;
    if (lastIndexOf) {
        position = length - vLength;
        if (argumentCount > 1) {
            double d;
            if (context->ToFloat64(&d, argumentValues[1]))
                goto fail;
            if (!isnan(d)) {
                if (d <= 0)
                    position = 0;
                else if (d < position)
                    position = d;
            }
        }
        start = position;
        stop = 0;
        inc = -1;
    } else {
        position = 0;
        if (argumentCount > 1) {
            if (JS_ToInt32Clamp(context, &position, argumentValues[1], 0, length, 0))
                goto fail;
        }
        start = position;
        stop = length - vLength;
        inc = 1;
    }
    returnValue = -1;
    if (length >= vLength && inc * (stop - start) >= 0) {
        for (i = start;; i += inc) {
            if (!stringCompare(p, p1, i, 0, vLength)) {
                returnValue = i;
                break;
            }
            if (i == stop)
                break;
        }
    }
    context->FreeValue(str);
    context->FreeValue(v);
    return context->NewInt32(returnValue);

fail:
    context->FreeValue(str);
    context->FreeValue(v);
    return JS_EXCEPTION;
}

/* return < 0 if exception or TRUE/FALSE */

static JSValue jsStringIncludes(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSValue str, v = JS_UNDEFINED;
    int i, length, vLength, position, start, stop, returnValue;
    JSString *p;
    JSString *p1;

    str = JS_ToStringCheckObject(context, thisValue);
    if (JS_IsException(str))
        return str;
    returnValue = jsIsRegexp(context, argumentValues[0]);
    if (returnValue) {
        if (returnValue > 0)
            context->ThrowTypeError("regexp not supported");
        goto fail;
    }
    v = context->ToString(argumentValues[0]);
    if (JS_IsException(v))
        goto fail;
    p = JS_VALUE_GET_STRING(str);
    p1 = JS_VALUE_GET_STRING(v);
    length = p->length;
    vLength = p1->length;
    position = (magic == 2) ? length : 0;
    if (argumentCount > 1 && !JS_IsUndefined(argumentValues[1])) {
        if (JS_ToInt32Clamp(context, &position, argumentValues[1], 0, length, 0))
            goto fail;
    }
    length -= vLength;
    returnValue = 0;
    if (magic == 0) {
        start = position;
        stop = length;
    } else {
        if (magic == 1) {
            if (position > length)
                goto done;
        } else {
            position -= vLength;
        }
        start = stop = position;
    }
    if (start >= 0 && start <= stop) {
        for (i = start;; i++) {
            if (!stringCompare(p, p1, i, 0, vLength)) {
                returnValue = 1;
                break;
            }
            if (i == stop)
                break;
        }
    }
 done:
    context->FreeValue(str);
    context->FreeValue(v);
    return context->NewBool(returnValue);

fail:
    context->FreeValue(str);
    context->FreeValue(v);
    return JS_EXCEPTION;
}

static int checkRegexpGFlag(JSContext *context, JSValueConst regexp)
{
    int returnValue;
    JSValue flags;

    returnValue = jsIsRegexp(context, regexp);
    if (returnValue < 0)
        return -1;
    if (returnValue) {
        flags = context->GetProperty(regexp, JS_ATOM_flags);
        if (JS_IsException(flags))
            return -1;
        if (JS_IsUndefined(flags) || JS_IsNull(flags)) {
            context->ThrowTypeError("cannot convert to object");
            return -1;
        }
        flags = JS_ToStringFree(context, flags);
        if (JS_IsException(flags))
            return -1;
        returnValue = stringIndexofChar(JS_VALUE_GET_STRING(flags), 'g', 0);
        context->FreeValue(flags);
        if (returnValue < 0) {
            context->ThrowTypeError("regexp must have the 'g' flag");
            return -1;
        }
    }
    return 0;
}

static JSValue jsStringMatch(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues, int atom)
{
    // match(rx), search(rx), matchAll(rx)
    // atom is JS_ATOM_Symbol_match, JS_ATOM_Symbol_search, or JS_ATOM_Symbol_matchAll
    JSValueConst O = thisValue, regexp = argumentValues[0], arguments[2];
    JSValue matcher, S, rx, result, str;
    int argumentsLength;

    if (JS_IsUndefined(O) || JS_IsNull(O))
        return context->ThrowTypeError("cannot convert to object");

    if (JS_IsObject(regexp)) {
        matcher = context->GetProperty(regexp, atom);
        if (JS_IsException(matcher))
            return JS_EXCEPTION;
        if (atom == JS_ATOM_Symbol_matchAll) {
            if (checkRegexpGFlag(context, regexp) < 0) {
                context->FreeValue(matcher);
                return JS_EXCEPTION;
            }
        }
        if (!JS_IsUndefined(matcher) && !JS_IsNull(matcher)) {
            return JS_CallFree(context, matcher, regexp, 1, &O);
        }
    }
    S = context->ToString(O);
    if (JS_IsException(S))
        return JS_EXCEPTION;
    argumentsLength = 1;
    arguments[0] = regexp;
    str = JS_UNDEFINED;
    if (atom == JS_ATOM_Symbol_matchAll) {
        str = jsNewString8(context, CSTR("g"));
        if (JS_IsException(str))
            goto fail;
        arguments[argumentsLength++] = (JSValueConst)str;
    }
    rx = context->CallConstructor(context->regexpConstructor, argumentsLength, arguments);
    context->FreeValue(str);
    if (JS_IsException(rx)) {
    fail:
        context->FreeValue(S);
        return JS_EXCEPTION;
    }
    result = JS_InvokeFree(context, rx, atom, 1, (JSValueConst *)&S);
    context->FreeValue(S);
    return result;
}

/* if captures != NULL, captures_val and matched are
   ignored. Otherwise, captures_len is ignored. 'matched' is
   JS_UNDEFINED or a string. 'captures_val' is JS_UNDEFINED or an
   array. */
int js_string_GetSubstitution(JSContext *context,
                                     StringBuffer *b,
                                     JSValueConst matched,
                                     JSString *stackPointer,
                                     uint32_t position,
                                     JSValueConst capturesValue,
                                     JSValueConst namedCaptures,
                                     JSValueConst rep,
                                     uint8_t **captures,
                                     uint32_t capturesLength)
{
    JSValue capture, name, s;
    uint32_t length, matchedLength;
    int i, j, j0, k, k1, shift;
    int c, c1;
    JSString *rp;

    if (rep.tag() != JS_TAG_STRING) {
        context->ThrowTypeError("not a string");
        goto exception;
    }
    shift = stackPointer->isWideChar;
    rp = JS_VALUE_GET_STRING(rep);

    if (captures) {
        matchedLength = (captures[1] - captures[0]) >> shift;
    } else {
        capturesLength = 0;
        if (!JS_IsUndefined(capturesValue)) {
            /* captures_val is always an Array if not undefined */
            if (jsGetLength32(context, &capturesLength, capturesValue))
                goto exception;
        }
        /* 'matched' is a string */
        if (jsGetLength32(context, &matchedLength, matched))
            goto exception;
    }

    length = rp->length;
    i = 0;
    for(;;) {
        j = stringIndexofChar(rp, '$', i);
        if (j < 0 || j + 1 >= length)
            break;
        stringBufferConcat(b, rp, i, j);
        j0 = j++;
        c = stringGet(rp, j++);
        if (c == '$') {
            stringBufferPutc8(b, '$');
        } else if (c == '&') {
            if (captures) {
                stringBufferConcat(b, stackPointer, position, position + matchedLength);
            } else {
                if (stringBufferConcatValue(b, matched))
                    goto exception;
            }
        } else if (c == '`') {
            stringBufferConcat(b, stackPointer, 0, position);
        } else if (c == '\'') {
            stringBufferConcat(b, stackPointer, position + matchedLength, stackPointer->length);
        } else if (c >= '0' && c <= '9') {
            k = c - '0';
            if (j < length) {
                c1 = stringGet(rp, j);
                if (c1 >= '0' && c1 <= '9') {
                    /* This behavior is specified in ES6 and refined in ECMA 2019 */
                    /* ECMA 2019 does not have the extra test, but
                       Test262 S15.5.4.11_A3_T1..3 require this behavior */
                    k1 = k * 10 + c1 - '0';
                    if (k1 >= 1 && k1 < capturesLength) {
                        k = k1;
                        j++;
                    }
                }
            }
            if (k >= 1 && k < capturesLength) {
                if (captures) {
                    int start, end;
                    if (captures[2 * k] && captures[2 * k + 1]) {
                        start = (captures[2 * k] - stackPointer->u.str8) >> shift;
                        end = (captures[2 * k + 1] - stackPointer->u.str8) >> shift;
                        stringBufferConcat(b, stackPointer, start, end);
                    }
                } else {
                    s = JS_GetPropertyInt64(context, capturesValue, k);
                    if (JS_IsException(s))
                        goto exception;
                    if (!JS_IsUndefined(s)) {
                        if (stringBufferConcatValueFree(b, s))
                            goto exception;
                    }
                }
            } else {
                goto norep;
            }
        } else if (c == '<' && !JS_IsUndefined(namedCaptures)) {
            k = stringIndexofChar(rp, '>', j);
            if (k < 0)
                goto norep;
            name = jsSubtractString(context, rp, j, k);
            if (JS_IsException(name))
                goto exception;
            capture = JS_GetPropertyValue(context, namedCaptures, name);
            if (JS_IsException(capture))
                goto exception;
            if (!JS_IsUndefined(capture)) {
                if (stringBufferConcatValueFree(b, capture))
                    goto exception;
            }
            j = k + 1;
        } else {
        norep:
            stringBufferConcat(b, rp, j0, j);
        }
        i = j;
    }
    stringBufferConcat(b, rp, i, rp->length);
    return 0;
exception:
    return -1;
}

static JSValue jsStringReplace(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues,
                                 int is_replaceAll)
{
    // replace(rx, rep)
    JSValueConst O = thisValue, searchValue = argumentValues[0], replaceValue = argumentValues[1];
    JSValueConst arguments[3];
    JSValue str, searchString, replaceValue_str, replString;
    JSString *stackPointer, *searchp;
    StringBuffer bS, *b = &bS;
    int position, functionalReplace, endOfLastMatch;
    BOOL is_first;

    if (JS_IsUndefined(O) || JS_IsNull(O))
        return context->ThrowTypeError("cannot convert to object");

    searchString = JS_UNDEFINED;
    replaceValue_str = JS_UNDEFINED;
    replString = JS_UNDEFINED;

    if (JS_IsObject(searchValue)) {
        JSValue replacer;
        if (is_replaceAll) {
            if (checkRegexpGFlag(context, searchValue) < 0)
                return JS_EXCEPTION;
        }
        replacer = context->GetProperty(searchValue, JS_ATOM_Symbol_replace);
        if (JS_IsException(replacer))
            return JS_EXCEPTION;
        if (!JS_IsUndefined(replacer) && !JS_IsNull(replacer)) {
            arguments[0] = O;
            arguments[1] = replaceValue;
            return JS_CallFree(context, replacer, searchValue, 2, arguments);
        }
    }
    stringBufferInitialize(context, b, 0);

    str = context->ToString(O);
    if (JS_IsException(str))
        goto exception;
    searchString = context->ToString(searchValue);
    if (JS_IsException(searchString))
        goto exception;
    functionalReplace = JS_IsFunction(context, replaceValue);
    if (!functionalReplace) {
        replaceValue_str = context->ToString(replaceValue);
        if (JS_IsException(replaceValue_str))
            goto exception;
    }

    stackPointer = JS_VALUE_GET_STRING(str);
    searchp = JS_VALUE_GET_STRING(searchString);
    endOfLastMatch = 0;
    is_first = TRUE;
    for(;;) {
        if (unlikely(searchp->length == 0)) {
            if (is_first)
                position = 0;
            else if (endOfLastMatch >= stackPointer->length)
                position = -1;
            else
                position = endOfLastMatch + 1;
        } else {
            position = stringIndexof(stackPointer, searchp, endOfLastMatch);
        }
        if (position < 0) {
            if (is_first) {
                stringBufferFree(b);
                context->FreeValue(searchString);
                context->FreeValue(replaceValue_str);
                return str;
            } else {
                break;
            }
        }

        stringBufferConcat(b, stackPointer, endOfLastMatch, position);

        if (functionalReplace) {
            arguments[0] = searchString;
            arguments[1] = context->NewInt32(position);
            arguments[2] = str;
            replString = JS_ToStringFree(context, context->Call(replaceValue, JS_UNDEFINED, 3, arguments));
            if (JS_IsException(replString))
                goto exception;
            stringBufferConcatValueFree(b, replString);
        } else {
            if (js_string_GetSubstitution(context, b, searchString, stackPointer, position,
                                          JS_UNDEFINED, JS_UNDEFINED, replaceValue_str,
                                          NULL, 0)) {
                goto exception;
            }
        }

        endOfLastMatch = position + searchp->length;
        is_first = FALSE;
        if (!is_replaceAll)
            break;
    }
    stringBufferConcat(b, stackPointer, endOfLastMatch, stackPointer->length);
    context->FreeValue(searchString);
    context->FreeValue(replaceValue_str);
    context->FreeValue(str);
    return stringBufferEnd(b);

exception:
    stringBufferFree(b);
    context->FreeValue(searchString);
    context->FreeValue(replaceValue_str);
    context->FreeValue(str);
    return JS_EXCEPTION;
}

static JSValue jsStringSplit(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues)
{
    // split(sep, limit)
    JSValueConst O = thisValue, separator = argumentValues[0], limit = argumentValues[1];
    JSValueConst arguments[2];
    JSValue S, A, R, T;
    uint32_t lim, lengthA;
    int64_t p, q, s, r, e;
    JSString *stackPointer, *rp;

    if (JS_IsUndefined(O) || JS_IsNull(O))
        return context->ThrowTypeError("cannot convert to object");

    S = JS_UNDEFINED;
    A = JS_UNDEFINED;
    R = JS_UNDEFINED;

    if (JS_IsObject(separator)) {
        JSValue splitter;
        splitter = context->GetProperty(separator, JS_ATOM_Symbol_split);
        if (JS_IsException(splitter))
            return JS_EXCEPTION;
        if (!JS_IsUndefined(splitter) && !JS_IsNull(splitter)) {
            arguments[0] = O;
            arguments[1] = limit;
            return JS_CallFree(context, splitter, separator, 2, arguments);
        }
    }
    S = context->ToString(O);
    if (JS_IsException(S))
        goto exception;
    A = context->NewArray();
    if (JS_IsException(A))
        goto exception;
    lengthA = 0;
    if (JS_IsUndefined(limit)) {
        lim = 0xffffffff;
    } else {
        if (context->ToUint32(&lim, limit) < 0)
            goto exception;
    }
    stackPointer = JS_VALUE_GET_STRING(S);
    s = stackPointer->length;
    R = context->ToString(separator);
    if (JS_IsException(R))
        goto exception;
    rp = JS_VALUE_GET_STRING(R);
    r = rp->length;
    p = 0;
    if (lim == 0)
        goto done;
    if (JS_IsUndefined(separator))
        goto addTail;
    if (s == 0) {
        if (r != 0)
            goto addTail;
        goto done;
    }
    for (q = p; (q += !r) <= s - r - !r; q = p = e + r) {
        e = stringIndexof(stackPointer, rp, q);
        if (e < 0)
            break;
        T = jsSubtractString(context, stackPointer, p, e);
        if (JS_IsException(T))
            goto exception;
        if (JS_CreateDataPropertyUint32(context, A, lengthA++, T, 0) < 0)
            goto exception;
        if (lengthA == lim)
            goto done;
    }
addTail:
    T = jsSubtractString(context, stackPointer, p, s);
    if (JS_IsException(T))
        goto exception;
    if (JS_CreateDataPropertyUint32(context, A, lengthA++, T,0 ) < 0)
        goto exception;
done:
    context->FreeValue(S);
    context->FreeValue(R);
    return A;

exception:
    context->FreeValue(A);
    context->FreeValue(S);
    context->FreeValue(R);
    return JS_EXCEPTION;
}

static JSValue jsStringSubstring(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    JSValue str, returnValue;
    int a, b, start, end;
    JSString *p;

    str = JS_ToStringCheckObject(context, thisValue);
    if (JS_IsException(str))
        return str;
    p = JS_VALUE_GET_STRING(str);
    if (JS_ToInt32Clamp(context, &a, argumentValues[0], 0, p->length, 0)) {
        context->FreeValue(str);
        return JS_EXCEPTION;
    }
    b = p->length;
    if (!JS_IsUndefined(argumentValues[1])) {
        if (JS_ToInt32Clamp(context, &b, argumentValues[1], 0, p->length, 0)) {
            context->FreeValue(str);
            return JS_EXCEPTION;
        }
    }
    if (a < b) {
        start = a;
        end = b;
    } else {
        start = b;
        end = a;
    }
    returnValue = jsSubtractString(context, p, start, end);
    context->FreeValue(str);
    return returnValue;
}

static JSValue jsStringSubstr(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    JSValue str, returnValue;
    int a, length, n;
    JSString *p;

    str = JS_ToStringCheckObject(context, thisValue);
    if (JS_IsException(str))
        return str;
    p = JS_VALUE_GET_STRING(str);
    length = p->length;
    if (JS_ToInt32Clamp(context, &a, argumentValues[0], 0, length, length)) {
        context->FreeValue(str);
        return JS_EXCEPTION;
    }
    n = length - a;
    if (!JS_IsUndefined(argumentValues[1])) {
        if (JS_ToInt32Clamp(context, &n, argumentValues[1], 0, length - a, 0)) {
            context->FreeValue(str);
            return JS_EXCEPTION;
        }
    }
    returnValue = jsSubtractString(context, p, a, a + n);
    context->FreeValue(str);
    return returnValue;
}

static JSValue jsStringSlice(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues)
{
    JSValue str, returnValue;
    int length, start, end;
    JSString *p;

    str = JS_ToStringCheckObject(context, thisValue);
    if (JS_IsException(str))
        return str;
    p = JS_VALUE_GET_STRING(str);
    length = p->length;
    if (JS_ToInt32Clamp(context, &start, argumentValues[0], 0, length, length)) {
        context->FreeValue(str);
        return JS_EXCEPTION;
    }
    end = length;
    if (!JS_IsUndefined(argumentValues[1])) {
        if (JS_ToInt32Clamp(context, &end, argumentValues[1], 0, length, length)) {
            context->FreeValue(str);
            return JS_EXCEPTION;
        }
    }
    returnValue = jsSubtractString(context, p, start, maximumInt(end, start));
    context->FreeValue(str);
    return returnValue;
}

static JSValue jsStringPad(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues, int padEnd)
{
    JSValue str, v = JS_UNDEFINED;
    StringBuffer bS, *b = &bS;
    JSString *p, *p1 = NULL;
    int n, length, c = ' ';

    str = JS_ToStringCheckObject(context, thisValue);
    if (JS_IsException(str))
        goto fail1;
    if (context->ToInt32Sat(&n, argumentValues[0]))
        goto fail2;
    p = JS_VALUE_GET_STRING(str);
    length = p->length;
    if (length >= n)
        return str;
    if (argumentCount > 1 && !JS_IsUndefined(argumentValues[1])) {
        v = context->ToString(argumentValues[1]);
        if (JS_IsException(v))
            goto fail2;
        p1 = JS_VALUE_GET_STRING(v);
        if (p1->length == 0) {
            context->FreeValue(v);
            return str;
        }
        if (p1->length == 1) {
            c = stringGet(p1, 0);
            p1 = NULL;
        }
    }
    if (n > JS_STRING_LEN_MAX) {
        context->ThrowRangeError("invalid string length");
        goto fail3;
    }
    if (stringBufferInitialize(context, b, n))
        goto fail3;
    n -= length;
    if (padEnd) {
        if (stringBufferConcat(b, p, 0, length))
            goto fail;
    }
    if (p1) {
        while (n > 0) {
            int chunk = minimumInt(n, p1->length);
            if (stringBufferConcat(b, p1, 0, chunk))
                goto fail;
            n -= chunk;
        }
    } else {
        if (stringBufferFill(b, c, n))
            goto fail;
    }
    if (!padEnd) {
        if (stringBufferConcat(b, p, 0, length))
            goto fail;
    }
    context->FreeValue(v);
    context->FreeValue(str);
    return stringBufferEnd(b);

fail:
    stringBufferFree(b);
fail3:
    context->FreeValue(v);
fail2:
    context->FreeValue(str);
fail1:
    return JS_EXCEPTION;
}

static JSValue jsStringRepeat(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    JSValue str;
    StringBuffer bS, *b = &bS;
    JSString *p;
    int64_t value;
    int n, length, returnValue;

    str = JS_ToStringCheckObject(context, thisValue);
    if (JS_IsException(str))
        goto fail;
    returnValue = JS_ToInt64SatF(context, &value, argumentValues[0]);
    if (returnValue < 0)
        goto fail;
    if (value < 0 || returnValue == JS_TO_INT64_SAT_INF) {
        context->ThrowRangeError("invalid repeat count");
        goto fail;
    }
    p = JS_VALUE_GET_STRING(str);
    length = p->length;
    if (length == 0 || value == 1)
        return str;
    if (value > INT32_MAX)
        goto stringTooLong;
    if (value * length > JS_STRING_LEN_MAX) {
    stringTooLong:
        context->ThrowRangeError("string too long");
        goto fail;
    }
    n = value;
    if (stringBufferInit2(context, b, n * length, p->isWideChar))
        goto fail;
    if (length == 1) {
        stringBufferFill(b, stringGet(p, 0), n);
    } else {
        while (n-- > 0) {
            stringBufferConcat(b, p, 0, length);
        }
    }
    context->FreeValue(str);
    return stringBufferEnd(b);

fail:
    context->FreeValue(str);
    return JS_EXCEPTION;
}

static JSValue jsStringTrim(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSValue str, returnValue;
    int a, b, length;
    JSString *p;

    str = JS_ToStringCheckObject(context, thisValue);
    if (JS_IsException(str))
        return str;
    p = JS_VALUE_GET_STRING(str);
    a = 0;
    b = length = p->length;
    if (magic & 1) {
        while (a < length && lreIsSpace(stringGet(p, a)))
            a++;
    }
    if (magic & 2) {
        while (b > a && lreIsSpace(stringGet(p, b - 1)))
            b--;
    }
    returnValue = jsSubtractString(context, p, a, b);
    context->FreeValue(str);
    return returnValue;
}

/* return 0 if before the first char */
static int stringPrevc(JSString *p, int *pidx)
{
    int index, c, c1;

    index = *pidx;
    if (index <= 0)
        return 0;
    index--;
    if (p->isWideChar) {
        c = p->u.str16[index];
        if (isLoSurrogate(c) && index > 0) {
            c1 = p->u.str16[index - 1];
            if (isHiSurrogate(c1)) {
                c = fromSurrogate(c1, c);
                index--;
            }
        }
    } else {
        c = p->u.str8[index];
    }
    *pidx = index;
    return c;
}

static BOOL testFinalSigma(JSString *p, int sigmaPosition)
{
    int k, c1;

    /* before C: skip case ignorable chars and check there is
       a cased letter */
    k = sigmaPosition;
    for(;;) {
        c1 = stringPrevc(p, &k);
        if (!lreIsCaseIgnorable(c1))
            break;
    }
    if (!lreIsCased(c1))
        return FALSE;

    /* after C: skip case ignorable chars and check there is
       no cased letter */
    k = sigmaPosition + 1;
    for(;;) {
        if (k >= p->length)
            return TRUE;
        c1 = stringGetc(p, &k);
        if (!lreIsCaseIgnorable(c1))
            break;
    }
    return !lreIsCased(c1);
}

static int jsGetLocaleLang(JSContext *context, int argumentCount, JSValueConst *argumentValues)
{
    const JSLocaleCallbacks *lc = context->localeCallbacks;
    if (lc && lc->getStringLocaleLang)
        return lc->getStringLocaleLang(context, argumentCount, argumentValues);
    return 0;
}

static JSValue js_string_toLowerCase(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues, int toLower)
{
    JSValue value;
    StringBuffer bS, *b = &bS;
    JSString *p;
    int i, c, j, l;
    int isLocale = toLower >= 2;
    int caseDirectory = toLower & 1;
    int localeLang = 0;
    uint32_t result[LRE_CC_RES_LEN_MAX];

    if (isLocale) {
        localeLang = jsGetLocaleLang(context, argumentCount, argumentValues);
        if (localeLang < 0)
            return JS_EXCEPTION;
    }

    value = JS_ToStringCheckObject(context, thisValue);
    if (JS_IsException(value))
        return value;
    p = JS_VALUE_GET_STRING(value);
    if (p->length == 0)
        return value;
    if (stringBufferInitialize(context, b, p->length))
        goto fail;
    for(i = 0; i < p->length;) {
        c = stringGetc(p, &i);
        if (c == 0x3a3 && caseDirectory && testFinalSigma(p, i - 1)) {
            result[0] = 0x3c2; /* final sigma */
            l = 1;
        } else if (localeLang == 1 && caseDirectory) {
            /* Turkish/Azeri lowercase */
            if (c == 0x0130) { /* İ → i */
                result[0] = 'i'; l = 1;
            } else if (c == 'I') {
                /* I → i if followed by COMBINING DOT ABOVE (U+0307) that can be removed */
                int k = i, hasDot = 0, blocked = 0;
                while (k < p->length) {
                    int c2 = stringGetc(p, &k);
                    if (!lreIsCaseIgnorable(c2))
                        break;
                    if (c2 == 0x0307) {
                        hasDot = 1;
                        break;
                    }
                    if (unicodeGetCc(c2) == 230)
                        blocked = 1;
                }
                if (hasDot && !blocked) {
                    /* output 'i' first, then intermediate case-ignorable chars, skip U+0307 */
                    stringBufferPutc(b, 'i');
                    l = 0;
                    while (i < p->length) {
                        int k2 = i;
                        int c2 = stringGetc(p, &k2);
                        if (c2 == 0x0307) {
                            i = k2;
                            break;
                        }
                        if (!lreIsCaseIgnorable(c2))
                            break;
                        stringBufferPutc(b, c2);
                        i = k2;
                    }
                } else {
                    result[0] = 0x0131; l = 1; /* I → ı */
                }
            } else {
                l = lreCaseConv(result, c, caseDirectory);
            }
        } else if (localeLang == 1 && !caseDirectory) {
            /* Turkish/Azeri uppercase */
            if (c == 'i') { /* i → İ */
                result[0] = 0x0130; l = 1;
            } else if (c == 0x0131) { /* ı → I */
                result[0] = 'I'; l = 1;
            } else {
                l = lreCaseConv(result, c, caseDirectory);
            }
        } else if (localeLang == 2 && caseDirectory) {
            /* Lithuanian lowercase */
            if (c == 'I' || c == 'J' || c == 0x012E) {
                /* Check if followed by class-230 combining mark */
                int k = i, hasCc230 = 0;
                while (k < p->length) {
                    int c2 = stringGetc(p, &k);
                    if (!lreIsCaseIgnorable(c2)) {
                        break;
                    }
                    if (unicodeGetCc(c2) == 230) {
                        hasCc230 = 1;
                        break;
                    }
                }
                if (hasCc230) {
                    l = lreCaseConv(result, c, caseDirectory);
                    for(j = 0; j < l; j++) {
                        if (stringBufferPutc(b, result[j]))
                            goto fail;
                    }
                    if (stringBufferPutc(b, 0x0307))
                        goto fail;
                    l = 0;
                } else {
                    l = lreCaseConv(result, c, caseDirectory);
                }
            } else if (c == 0x00CC) {
                /* I with grave → i + dot_above + grave */
                if (stringBufferPutc(b, 'i')) goto fail;
                if (stringBufferPutc(b, 0x0307)) goto fail;
                if (stringBufferPutc(b, 0x0300)) goto fail;
                l = 0;
            } else if (c == 0x00CD) {
                /* I with acute → i + dot_above + acute */
                if (stringBufferPutc(b, 'i')) goto fail;
                if (stringBufferPutc(b, 0x0307)) goto fail;
                if (stringBufferPutc(b, 0x0301)) goto fail;
                l = 0;
            } else if (c == 0x0128) {
                /* I with tilde → i + dot_above + tilde */
                if (stringBufferPutc(b, 'i')) goto fail;
                if (stringBufferPutc(b, 0x0307)) goto fail;
                if (stringBufferPutc(b, 0x0303)) goto fail;
                l = 0;
            } else {
                l = lreCaseConv(result, c, caseDirectory);
            }
        } else if (localeLang == 2 && !caseDirectory) {
            /* Lithuanian uppercase */
            if (lreIsSoftDotted(c)) {
                l = lreCaseConv(result, c, caseDirectory);
                for(j = 0; j < l; j++) {
                    if (stringBufferPutc(b, result[j]))
                        goto fail;
                }
                /* Look ahead for dot_above to consume */
                while (i < p->length) {
                    int k = i;
                    int c2 = stringGetc(p, &k);
                    if (c2 == 0x0307) {
                        i = k; /* skip dot_above */
                        break;
                    }
                    if (!lreIsCaseIgnorable(c2))
                        break;
                    if (stringBufferPutc(b, c2))
                        goto fail;
                    i = k;
                }
                l = 0;
            } else {
                l = lreCaseConv(result, c, caseDirectory);
            }
        } else {
            l = lreCaseConv(result, c, caseDirectory);
        }
        for(j = 0; j < l; j++) {
            if (stringBufferPutc(b, result[j]))
                goto fail;
        }
    }
    context->FreeValue(value);
    return stringBufferEnd(b);
 fail:
    context->FreeValue(value);
    stringBufferFree(b);
    return JS_EXCEPTION;
}

#ifdef CONFIG_ALL_UNICODE

/* return (-1, NULL) if exception, otherwise (len, buf) */
int JSContext::ToUTF32String(uint32_t **pbuf, JSValueConst val1)
{
    JSContext *context = this;
    JSValue value;
    JSString *p;
    uint32_t *buffer;
    int i, j, length;

    value = context->ToString(val1);
    if (JS_IsException(value))
        return -1;
    p = JS_VALUE_GET_STRING(value);
    length = p->length;
    /* UTF32 buffer length is len minus the number of correct surrogates pairs */
    buffer = (uint32_t *)context->MallocArray(maximumInt(length, 1), sizeof(buffer[0]));
    if (!buffer) {
        context->FreeValue(value);
        goto fail;
    }
    for(i = j = 0; i < length;)
        buffer[j++] = stringGetc(p, &i);
    context->FreeValue(value);
    *pbuf = buffer;
    return j;
 fail:
    *pbuf = NULL;
    return -1;
}

static JSValue JS_NewUTF32String(JSContext *context, const uint32_t *buffer, int length)
{
    int i;
    StringBuffer bS, *b = &bS;
    if (stringBufferInitialize(context, b, length))
        return JS_EXCEPTION;
    for(i = 0; i < length; i++) {
        if (stringBufferPutc(b, buffer[i]))
            goto fail;
    }
    return stringBufferEnd(b);
 fail:
    stringBufferFree(b);
    return JS_EXCEPTION;
}

static int jsStringNormalize1(JSContext *context, uint32_t **poutBuffer,
                                JSValueConst value,
                                UnicodeNormalizationEnum n_type)
{
    int bufferLength, outLength;
    uint32_t *buffer, *out_buf;

    bufferLength = context->ToUTF32String(&buffer, value);
    if (bufferLength < 0)
        return -1;
    outLength = unicodeNormalize(&out_buf, buffer, bufferLength, n_type,
                                context->runtime, (DynBufReallocFunc *)jsReallocateRuntime);
    context->Free(buffer);
    if (outLength < 0)
        return -1;
    *poutBuffer = out_buf;
    return outLength;
}

static JSValue jsStringNormalize(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    const char *form, *p;
    size_t formLength;
    int isCompat, outLength;
    UnicodeNormalizationEnum n_type;
    JSValue value;
    uint32_t *out_buf;

    value = JS_ToStringCheckObject(context, thisValue);
    if (JS_IsException(value))
        return value;

    if (argumentCount == 0 || JS_IsUndefined(argumentValues[0])) {
        n_type = UNICODE_NFC;
    } else {
        form = context->ToCStringLen(&formLength, argumentValues[0]);
        if (!form)
            goto fail1;
        p = form;
        if (p[0] != 'N' || p[1] != 'F')
            goto badForm;
        p += 2;
        isCompat = FALSE;
        if (*p == 'K') {
            isCompat = TRUE;
            p++;
        }
        if (*p == 'C' || *p == 'D') {
            n_type = (UnicodeNormalizationEnum)(UNICODE_NFC + isCompat * 2 + (*p - 'C'));
            if ((p + 1 - form) != formLength)
                goto badForm;
        } else {
        badForm:
            context->FreeCString(form);
            context->ThrowRangeError("bad normalization form");
        fail1:
            context->FreeValue(value);
            return JS_EXCEPTION;
        }
        context->FreeCString(form);
    }

    outLength = jsStringNormalize1(context, &out_buf, value, n_type);
    context->FreeValue(value);
    if (outLength < 0)
        return JS_EXCEPTION;
    value = JS_NewUTF32String(context, out_buf, outLength);
    context->Free(out_buf);
    return value;
}

/* return < 0, 0 or > 0 */
static int js_UTF32_compare(const uint32_t *buf1, int buf1Length,
                            const uint32_t *buf2, int buf2Length)
{
    int i, length, c, result;
    length = minimumInt(buf1Length, buf2Length);
    for(i = 0; i < length; i++) {
        /* Note: range is limited so a subtraction is valid */
        c = buf1[i] - buf2[i];
        if (c != 0)
            return c;
    }
    if (buf1Length == buf2Length)
        result = 0;
    else if (buf1Length < buf2Length)
        result = -1;
    else
        result = 1;
    return result;
}

static JSValue js_string_localeCompare(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    JSValue a, b;
    int cmp, a_len, bLength;
    uint32_t *aBuffer, *bBuffer;

    if (context->localeCallbacks && context->localeCallbacks->string_localeCompare)
        return context->localeCallbacks->string_localeCompare(context, thisValue, argumentCount, argumentValues);
    
    a = JS_ToStringCheckObject(context, thisValue);
    if (JS_IsException(a))
        return JS_EXCEPTION;
    b = context->ToString(argumentValues[0]);
    if (JS_IsException(b)) {
        context->FreeValue(a);
        return JS_EXCEPTION;
    }
    a_len = jsStringNormalize1(context, &aBuffer, a, UNICODE_NFC);
    context->FreeValue(a);
    if (a_len < 0) {
        context->FreeValue(b);
        return JS_EXCEPTION;
    }

    bLength = jsStringNormalize1(context, &bBuffer, b, UNICODE_NFC);
    context->FreeValue(b);
    if (bLength < 0) {
        context->Free(aBuffer);
        return JS_EXCEPTION;
    }
    cmp = js_UTF32_compare(aBuffer, a_len, bBuffer, bLength);
    context->Free(aBuffer);
    context->Free(bBuffer);
    return context->NewInt32(cmp);
}
#else /* CONFIG_ALL_UNICODE */
static JSValue js_string_localeCompare(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    JSValue a, b;
    int cmp;

    if (context->localeCallbacks && context->localeCallbacks->string_localeCompare)
        return context->localeCallbacks->string_localeCompare(context, thisValue, argumentCount, argumentValues);

    a = JS_ToStringCheckObject(context, thisValue);
    if (JS_IsException(a))
        return JS_EXCEPTION;
    b = context->ToString(argumentValues[0]);
    if (JS_IsException(b)) {
        context->FreeValue(a);
        return JS_EXCEPTION;
    }
    cmp = jsStringCompare(context, JS_VALUE_GET_STRING(a), JS_VALUE_GET_STRING(b));
    context->FreeValue(a);
    context->FreeValue(b);
    return context->NewInt32(cmp);
}
#endif /* !CONFIG_ALL_UNICODE */

/* also used for String.prototype.valueOf */
static JSValue js_string_toString(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    return js_thisStringValue(context, thisValue);
}

/* String Iterator */

static JSValue jsStringIteratorNext(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues,
                                       BOOL *pdone, int magic)
{
    JSArrayIteratorData *it;
    uint32_t index, c, start;
    JSString *p;

    it = (JSArrayIteratorData *)context->GetOpaque2(thisValue, JS_CLASS_STRING_ITERATOR);
    if (!it) {
        *pdone = FALSE;
        return JS_EXCEPTION;
    }
    if (JS_IsUndefined(it->object))
        goto done;
    p = JS_VALUE_GET_STRING(it->object);
    index = it->index;
    if (index >= p->length) {
        context->FreeValue(it->object);
        it->object = JS_UNDEFINED;
    done:
        *pdone = TRUE;
        return JS_UNDEFINED;
    }

    start = index;
    c = stringGetc(p, (int *)&index);
    it->index = index;
    *pdone = FALSE;
    if (c <= 0xffff) {
        return jsNewStringChar(context, c);
    } else {
        return jsNewString16Length(context, p->u.str16 + start, 2);
    }
}

/* ES6 Annex B 2.3.2 etc. */
enum {
    magicStringAnchor,
    magicStringBig,
    magicStringBlink,
    magicStringBold,
    magicStringFixed,
    magicStringFontcolor,
    magicStringFontsize,
    magicStringItalics,
    magicStringLink,
    magicStringSmall,
    magicStringStrike,
    magicStringSubtract,
    magicStringSup,
};

static JSValue js_string_CreateHTML(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSValue str;
    const JSString *p;
    StringBuffer bS, *b = &bS;
    static struct { CString tag, attribute; } const defs[] = {
        { CSTR("a"), CSTR("name") }, { CSTR("big"), {} }, { CSTR("blink"), {} }, { CSTR("b"), {} },
        { CSTR("tt"), {} }, { CSTR("font"), CSTR("color") }, { CSTR("font"), CSTR("size") }, { CSTR("i"), {} },
        { CSTR("a"), CSTR("href") }, { CSTR("small"), {} }, { CSTR("strike"), {} },
        { CSTR("sub"), {} }, { CSTR("sup"), {} },
    };

    str = JS_ToStringCheckObject(context, thisValue);
    if (JS_IsException(str))
        return JS_EXCEPTION;
    stringBufferInitialize(context, b, 7);
    stringBufferPutc8(b, '<');
    stringBufferPuts8(b, defs[magic].tag);
    if (defs[magic].attribute.p) {
        // r += " " + attr + "=\"" + value + "\"";
        JSValue value;
        int i;

        stringBufferPutc8(b, ' ');
        stringBufferPuts8(b, defs[magic].attribute);
        stringBufferPuts8(b, CSTR("=\""));
        value = JS_ToStringCheckObject(context, argumentValues[0]);
        if (JS_IsException(value)) {
            context->FreeValue(str);
            stringBufferFree(b);
            return JS_EXCEPTION;
        }
        p = JS_VALUE_GET_STRING(value);
        for (i = 0; i < p->length; i++) {
            int c = stringGet(p, i);
            if (c == '"') {
                stringBufferPuts8(b, CSTR("&quot;"));
            } else {
                stringBufferPutc16(b, c);
            }
        }
        context->FreeValue(value);
        stringBufferPutc8(b, '\"');
    }
    // return r + ">" + str + "</" + tag + ">";
    stringBufferPutc8(b, '>');
    stringBufferConcatValueFree(b, str);
    stringBufferPuts8(b, CSTR("</"));
    stringBufferPuts8(b, defs[magic].tag);
    stringBufferPutc8(b, '>');
    return stringBufferEnd(b);
}

const JSCFunctionListEntry jsStringFunctions[] = {
    JS_CFUNC_DEF("fromCharCode", 1, js_string_fromCharCode ),
    JS_CFUNC_DEF("fromCodePoint", 1, js_string_fromCodePoint ),
    JS_CFUNC_DEF("raw", 1, jsStringRaw ),
};

const JSCFunctionListEntry jsStringPrototypeFunctions[] = {
    JS_PROP_INT32_DEF("length", 0, JS_PROP_CONFIGURABLE ),
    JS_CFUNC_MAGIC_DEF("at", 1, js_string_charAt, 1 ),
    JS_CFUNC_DEF("charCodeAt", 1, js_string_charCodeAt ),
    JS_CFUNC_MAGIC_DEF("charAt", 1, js_string_charAt, 0 ),
    JS_CFUNC_DEF("concat", 1, jsStringConcat ),
    JS_CFUNC_DEF("codePointAt", 1, js_string_codePointAt ),
    JS_CFUNC_DEF("isWellFormed", 0, js_string_isWellFormed ),
    JS_CFUNC_DEF("toWellFormed", 0, js_string_toWellFormed ),
    JS_CFUNC_MAGIC_DEF("indexOf", 1, js_string_indexOf, 0 ),
    JS_CFUNC_MAGIC_DEF("lastIndexOf", 1, js_string_indexOf, 1 ),
    JS_CFUNC_MAGIC_DEF("includes", 1, jsStringIncludes, 0 ),
    JS_CFUNC_MAGIC_DEF("endsWith", 1, jsStringIncludes, 2 ),
    JS_CFUNC_MAGIC_DEF("startsWith", 1, jsStringIncludes, 1 ),
    JS_CFUNC_MAGIC_DEF("match", 1, jsStringMatch, JS_ATOM_Symbol_match ),
    JS_CFUNC_MAGIC_DEF("matchAll", 1, jsStringMatch, JS_ATOM_Symbol_matchAll ),
    JS_CFUNC_MAGIC_DEF("search", 1, jsStringMatch, JS_ATOM_Symbol_search ),
    JS_CFUNC_DEF("split", 2, jsStringSplit ),
    JS_CFUNC_DEF("substring", 2, jsStringSubstring ),
    JS_CFUNC_DEF("substr", 2, jsStringSubstr ),
    JS_CFUNC_DEF("slice", 2, jsStringSlice ),
    JS_CFUNC_DEF("repeat", 1, jsStringRepeat ),
    JS_CFUNC_MAGIC_DEF("replace", 2, jsStringReplace, 0 ),
    JS_CFUNC_MAGIC_DEF("replaceAll", 2, jsStringReplace, 1 ),
    JS_CFUNC_MAGIC_DEF("padEnd", 1, jsStringPad, 1 ),
    JS_CFUNC_MAGIC_DEF("padStart", 1, jsStringPad, 0 ),
    JS_CFUNC_MAGIC_DEF("trim", 0, jsStringTrim, 3 ),
    JS_CFUNC_MAGIC_DEF("trimEnd", 0, jsStringTrim, 2 ),
    JS_ALIAS_DEF("trimRight", "trimEnd" ),
    JS_CFUNC_MAGIC_DEF("trimStart", 0, jsStringTrim, 1 ),
    JS_ALIAS_DEF("trimLeft", "trimStart" ),
    JS_CFUNC_DEF("toString", 0, js_string_toString ),
    JS_CFUNC_DEF("valueOf", 0, js_string_toString ),
    JS_CFUNC_MAGIC_DEF("toLowerCase", 0, js_string_toLowerCase, 1 ),
    JS_CFUNC_MAGIC_DEF("toUpperCase", 0, js_string_toLowerCase, 0 ),
    JS_CFUNC_MAGIC_DEF("toLocaleLowerCase", 0, js_string_toLowerCase, 3 ),
    JS_CFUNC_MAGIC_DEF("toLocaleUpperCase", 0, js_string_toLowerCase, 2 ),
    JS_CFUNC_MAGIC_DEF("[Symbol.iterator]", 0, jsCreateArrayIterator, JS_ITERATOR_KIND_VALUE | 4 ),
    /* ES6 Annex B 2.3.2 etc. */
    JS_CFUNC_MAGIC_DEF("anchor", 1, js_string_CreateHTML, magicStringAnchor ),
    JS_CFUNC_MAGIC_DEF("big", 0, js_string_CreateHTML, magicStringBig ),
    JS_CFUNC_MAGIC_DEF("blink", 0, js_string_CreateHTML, magicStringBlink ),
    JS_CFUNC_MAGIC_DEF("bold", 0, js_string_CreateHTML, magicStringBold ),
    JS_CFUNC_MAGIC_DEF("fixed", 0, js_string_CreateHTML, magicStringFixed ),
    JS_CFUNC_MAGIC_DEF("fontcolor", 1, js_string_CreateHTML, magicStringFontcolor ),
    JS_CFUNC_MAGIC_DEF("fontsize", 1, js_string_CreateHTML, magicStringFontsize ),
    JS_CFUNC_MAGIC_DEF("italics", 0, js_string_CreateHTML, magicStringItalics ),
    JS_CFUNC_MAGIC_DEF("link", 1, js_string_CreateHTML, magicStringLink ),
    JS_CFUNC_MAGIC_DEF("small", 0, js_string_CreateHTML, magicStringSmall ),
    JS_CFUNC_MAGIC_DEF("strike", 0, js_string_CreateHTML, magicStringStrike ),
    JS_CFUNC_MAGIC_DEF("sub", 0, js_string_CreateHTML, magicStringSubtract ),
    JS_CFUNC_MAGIC_DEF("sup", 0, js_string_CreateHTML, magicStringSup ),
};

const JSCFunctionListEntry jsStringIteratorPrototypeFunctions[] = {
    JS_ITERATOR_NEXT_DEF("next", 0, jsStringIteratorNext, 0 ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "String Iterator", JS_PROP_CONFIGURABLE ),
};

static const JSCFunctionListEntry jsStringPrototypeNormalize[] = {
#ifdef CONFIG_ALL_UNICODE
    JS_CFUNC_DEF("normalize", 0, jsStringNormalize ),
#endif
    JS_CFUNC_DEF("localeCompare", 1, js_string_localeCompare ),
};

int JSContext::AddIntrinsicStringNormalize()
{
    JSContext *context = this;
    return context->SetPropertyFunctionList(context->classPrototype[JS_CLASS_STRING], jsStringPrototypeNormalize,
                                      countof(jsStringPrototypeNormalize));
}
