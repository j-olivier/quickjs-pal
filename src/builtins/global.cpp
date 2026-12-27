/*
 * QuickJS Javascript Engine
 *
 * URI handling and global object
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* URI handling */

static int stringGetHex(JSString *p, int k, int n) {
    int c = 0, h;
    while (n-- > 0) {
        if ((h = fromHex(stringGet(p, k++))) < 0)
            return -1;
        c = (c << 4) | h;
    }
    return c;
}

static int isURIReserved(int c) {
    return c < 0x100 && memchr(";/?:@&=+$,#", c, sizeof(";/?:@&=+$,#") - 1) != NULL;
}

static int __attribute__((format(printf, 2, 3))) js_throw_URIError(JSContext *context, const char *format, ...)
{
    va_list ap;

    va_start(ap, format);
    context->ThrowError(JS_URI_ERROR, format, ap);
    va_end(ap);
    return -1;
}

static int hexDecode(JSContext *context, JSString *p, int k) {
    int c;

    if (k >= p->length || stringGet(p, k) != '%')
        return js_throw_URIError(context, "expecting %%");
    if (k + 2 >= p->length || (c = stringGetHex(p, k + 1, 2)) < 0)
        return js_throw_URIError(context, "expecting hex digit");

    return c;
}

static JSValue js_global_decodeURI(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues, int isComponent)
{
    JSValue str;
    StringBuffer bS, *b = &bS;
    JSString *p;
    int k, c, c1, n, cMinimum;

    str = context->ToString(argumentValues[0]);
    if (JS_IsException(str))
        return str;

    stringBufferInitialize(context, b, 0);

    p = JS_VALUE_GET_STRING(str);
    for (k = 0; k < p->length;) {
        c = stringGet(p, k);
        if (c == '%') {
            c = hexDecode(context, p, k);
            if (c < 0)
                goto fail;
            k += 3;
            if (c < 0x80) {
                if (!isComponent && isURIReserved(c)) {
                    c = '%';
                    k -= 2;
                }
            } else {
                /* Decode URI-encoded UTF-8 sequence */
                if (c >= 0xc0 && c <= 0xdf) {
                    n = 1;
                    cMinimum = 0x80;
                    c &= 0x1f;
                } else if (c >= 0xe0 && c <= 0xef) {
                    n = 2;
                    cMinimum = 0x800;
                    c &= 0xf;
                } else if (c >= 0xf0 && c <= 0xf7) {
                    n = 3;
                    cMinimum = 0x10000;
                    c &= 0x7;
                } else {
                    n = 0;
                    cMinimum = 1;
                    c = 0;
                }
                while (n-- > 0) {
                    c1 = hexDecode(context, p, k);
                    if (c1 < 0)
                        goto fail;
                    k += 3;
                    if ((c1 & 0xc0) != 0x80) {
                        c = 0;
                        break;
                    }
                    c = (c << 6) | (c1 & 0x3f);
                }
                if (c < cMinimum || c > 0x10FFFF || isSurrogate(c)) {
                    js_throw_URIError(context, "malformed UTF-8");
                    goto fail;
                }
            }
        } else {
            k++;
        }
        stringBufferPutc(b, c);
    }
    context->FreeValue(str);
    return stringBufferEnd(b);

fail:
    context->FreeValue(str);
    stringBufferFree(b);
    return JS_EXCEPTION;
}

static int isUnescaped(int c) {
    static char const unescapedCharacters[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
        "abcdefghijklmnopqrstuvwxyz"
        "0123456789"
        "@*_+-./";
    return c < 0x100 &&
        memchr(unescapedCharacters, c, sizeof(unescapedCharacters) - 1);
}

static int isURIUnescaped(int c, int isComponent) {
    return c < 0x100 &&
        ((c >= 0x61 && c <= 0x7a) ||
         (c >= 0x41 && c <= 0x5a) ||
         (c >= 0x30 && c <= 0x39) ||
         memchr("-_.!~*'()", c, sizeof("-_.!~*'()") - 1) != NULL ||
         (!isComponent && isURIReserved(c)));
}

static int encodeURI_hex(StringBuffer *b, int c) {
    uint8_t buffer[6];
    int n = 0;
    const char *hex = "0123456789ABCDEF";

    buffer[n++] = '%';
    if (c >= 256) {
        buffer[n++] = 'u';
        buffer[n++] = hex[(c >> 12) & 15];
        buffer[n++] = hex[(c >>  8) & 15];
    }
    buffer[n++] = hex[(c >> 4) & 15];
    buffer[n++] = hex[(c >> 0) & 15];
    return stringBufferWrite8(b, buffer, n);
}

static JSValue js_global_encodeURI(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues,
                                   int isComponent)
{
    JSValue str;
    StringBuffer bS, *b = &bS;
    JSString *p;
    int k, c, c1;

    str = context->ToString(argumentValues[0]);
    if (JS_IsException(str))
        return str;

    p = JS_VALUE_GET_STRING(str);
    stringBufferInitialize(context, b, p->length);
    for (k = 0; k < p->length;) {
        c = stringGet(p, k);
        k++;
        if (isURIUnescaped(c, isComponent)) {
            stringBufferPutc16(b, c);
        } else {
            if (isLoSurrogate(c)) {
                js_throw_URIError(context, "invalid character");
                goto fail;
            } else if (isHiSurrogate(c)) {
                if (k >= p->length) {
                    js_throw_URIError(context, "expecting surrogate pair");
                    goto fail;
                }
                c1 = stringGet(p, k);
                k++;
                if (!isLoSurrogate(c1)) {
                    js_throw_URIError(context, "expecting surrogate pair");
                    goto fail;
                }
                c = fromSurrogate(c, c1);
            }
            if (c < 0x80) {
                encodeURI_hex(b, c);
            } else {
                /* XXX: use C UTF-8 conversion ? */
                if (c < 0x800) {
                    encodeURI_hex(b, (c >> 6) | 0xc0);
                } else {
                    if (c < 0x10000) {
                        encodeURI_hex(b, (c >> 12) | 0xe0);
                    } else {
                        encodeURI_hex(b, (c >> 18) | 0xf0);
                        encodeURI_hex(b, ((c >> 12) & 0x3f) | 0x80);
                    }
                    encodeURI_hex(b, ((c >> 6) & 0x3f) | 0x80);
                }
                encodeURI_hex(b, (c & 0x3f) | 0x80);
            }
        }
    }
    context->FreeValue(str);
    return stringBufferEnd(b);

fail:
    context->FreeValue(str);
    stringBufferFree(b);
    return JS_EXCEPTION;
}

static JSValue jsGlobalEscape(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    JSValue str;
    StringBuffer bS, *b = &bS;
    JSString *p;
    int i, length, c;

    str = context->ToString(argumentValues[0]);
    if (JS_IsException(str))
        return str;

    p = JS_VALUE_GET_STRING(str);
    stringBufferInitialize(context, b, p->length);
    for (i = 0, length = p->length; i < length; i++) {
        c = stringGet(p, i);
        if (isUnescaped(c)) {
            stringBufferPutc16(b, c);
        } else {
            encodeURI_hex(b, c);
        }
    }
    context->FreeValue(str);
    return stringBufferEnd(b);
}

static JSValue jsGlobalUnescape(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    JSValue str;
    StringBuffer bS, *b = &bS;
    JSString *p;
    int i, length, c, n;

    str = context->ToString(argumentValues[0]);
    if (JS_IsException(str))
        return str;

    stringBufferInitialize(context, b, 0);
    p = JS_VALUE_GET_STRING(str);
    for (i = 0, length = p->length; i < length; i++) {
        c = stringGet(p, i);
        if (c == '%') {
            if (i + 6 <= length
            &&  stringGet(p, i + 1) == 'u'
            &&  (n = stringGetHex(p, i + 2, 4)) >= 0) {
                c = n;
                i += 6 - 1;
            } else
            if (i + 3 <= length
            &&  (n = stringGetHex(p, i + 1, 2)) >= 0) {
                c = n;
                i += 3 - 1;
            }
        }
        stringBufferPutc16(b, c);
    }
    context->FreeValue(str);
    return stringBufferEnd(b);
}

/* global object */

const JSCFunctionListEntry jsGlobalFunctions[] = {
    JS_CFUNC_DEF("parseInt", 2, js_parseInt ),
    JS_CFUNC_DEF("parseFloat", 1, js_parseFloat ),
    JS_CFUNC_DEF("isNaN", 1, js_global_isNaN ),
    JS_CFUNC_DEF("isFinite", 1, js_global_isFinite ),

    JS_CFUNC_MAGIC_DEF("decodeURI", 1, js_global_decodeURI, 0 ),
    JS_CFUNC_MAGIC_DEF("decodeURIComponent", 1, js_global_decodeURI, 1 ),
    JS_CFUNC_MAGIC_DEF("encodeURI", 1, js_global_encodeURI, 0 ),
    JS_CFUNC_MAGIC_DEF("encodeURIComponent", 1, js_global_encodeURI, 1 ),
    JS_CFUNC_DEF("escape", 1, jsGlobalEscape ),
    JS_CFUNC_DEF("unescape", 1, jsGlobalUnescape ),
    JS_PROP_DOUBLE_DEF("Infinity", 1.0 / 0.0, 0 ),
    JS_PROP_DOUBLE_DEF("NaN", NAN, 0 ),
    JS_PROP_UNDEFINED_DEF("undefined", 0 ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "global", JS_PROP_CONFIGURABLE ),
    JS_CFUNC_DEF("eval", 1, jsGlobalEval ),
};
