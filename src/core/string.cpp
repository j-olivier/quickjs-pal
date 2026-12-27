/*
 * QuickJS Javascript Engine
 *
 * strings
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

JSValue jsNewString8Length(JSContext *context, const char *buffer, int length)
{
    JSString *str;

    if (length <= 0) {
        return context->AtomToString(JS_ATOM_empty_string);
    }
    str = jsAllocateString(context, length, 0);
    if (!str)
        return JS_EXCEPTION;
    memcpy(str->u.str8, buffer, length);
    str->u.str8[length] = '\0';
    return JS_MKPTR(JS_TAG_STRING, str);
}

JSValue jsNewString8(JSContext *context, CString str)
{
    return jsNewString8Length(context, str.p, str.length);
}

JSValue jsNewString16Length(JSContext *context, const uint16_t *buffer, int length)
{
    JSString *str;
    str = jsAllocateString(context, length, 1);
    if (!str)
        return JS_EXCEPTION;
    memcpy(str->u.str16, buffer, length * 2);
    return JS_MKPTR(JS_TAG_STRING, str);
}

JSValue jsNewStringChar(JSContext *context, uint16_t c)
{
    if (c < 0x100) {
        uint8_t ch8 = c;
        return jsNewString8Length(context, (const char *)&ch8, 1);
    } else {
        uint16_t ch16 = c;
        return jsNewString16Length(context, &ch16, 1);
    }
}

JSValue jsSubtractString(JSContext *context, JSString *p, int start, int end)
{
    int length = end - start;
    if (start == 0 && end == p->length) {
        return context->DupValue(JS_MKPTR(JS_TAG_STRING, p));
    }
    if (p->isWideChar && length > 0) {
        JSString *str;
        int i;
        uint16_t c = 0;
        for (i = start; i < end; i++) {
            c |= p->u.str16[i];
        }
        if (c > 0xFF)
            return jsNewString16Length(context, p->u.str16 + start, length);

        str = jsAllocateString(context, length, 0);
        if (!str)
            return JS_EXCEPTION;
        for (i = 0; i < length; i++) {
            str->u.str8[i] = p->u.str16[start + i];
        }
        str->u.str8[length] = '\0';
        return JS_MKPTR(JS_TAG_STRING, str);
    } else {
        return jsNewString8Length(context, (const char *)(p->u.str8 + start), length);
    }
}

/* It is valid to call string_buffer_end() and all string_buffer functions even
   if string_buffer_init() or another string_buffer function returns an error.
   If the error_status is set, string_buffer_end() returns JS_EXCEPTION.
 */
int stringBufferInit2(JSContext *context, StringBuffer *s, int size,
                               int isWide)
{
    s->context = context;
    s->size = size;
    s->length = 0;
    s->isWideChar = isWide;
    s->error_status = 0;
    s->str = jsAllocateString(context, size, isWide);
    if (unlikely(!s->str)) {
        s->size = 0;
        return s->error_status = -1;
    }
#ifdef DUMP_LEAKS
    /* the StringBuffer may reallocate the JSString, only link it at the end */
    listDel(&s->str->link);
#endif
    return 0;
}


void stringBufferFree(StringBuffer *s)
{
    s->context->Free(s->str);
    s->str = NULL;
}

static int stringBufferSetError(StringBuffer *s)
{
    s->context->Free(s->str);
    s->str = NULL;
    s->size = 0;
    s->length = 0;
    return s->error_status = -1;
}

static noInline int stringBufferWiden(StringBuffer *s, int size)
{
    JSString *str;
    size_t slack;
    int i;

    if (s->error_status)
        return -1;

    str = (JSString *)s->context->Realloc2(s->str, jsFlexSize(sizeof(JSString), size, 2), &slack);
    if (!str)
        return stringBufferSetError(s);
    size += slack >> 1;
    for(i = s->length; i-- > 0;) {
        str->u.str16[i] = str->u.str8[i];
    }
    s->isWideChar = 1;
    s->size = size;
    s->str = str;
    return 0;
}

static noInline int stringBufferReallocate(StringBuffer *s, int new_len, int c)
{
    JSString *newString;
    int new_size;
    size_t newSizeBytes, slack;

    if (s->error_status)
        return -1;

    if (new_len > JS_STRING_LEN_MAX) {
        s->context->ThrowInternalError("string too long");
        return stringBufferSetError(s);
    }
    new_size = minimumInt(maximumInt(new_len, s->size * 3 / 2), JS_STRING_LEN_MAX);
    if (!s->isWideChar && c >= 0x100) {
        return stringBufferWiden(s, new_size);
    }
    newSizeBytes = jsFlexSize(sizeof(JSString) + 1 - s->isWideChar, new_size, s->isWideChar ? 2 : 1);
    newString = (JSString *)s->context->Realloc2(s->str, newSizeBytes, &slack);
    if (!newString)
        return stringBufferSetError(s);
    new_size = minimumInt(new_size + (slack >> s->isWideChar), JS_STRING_LEN_MAX);
    s->size = new_size;
    s->str = newString;
    return 0;
}

static noInline int stringBufferPutc16Slow(StringBuffer *s, uint32_t c)
{
    if (unlikely(s->length >= s->size)) {
        if (stringBufferReallocate(s, s->length + 1, c))
            return -1;
    }
    if (s->isWideChar) {
        s->str->u.str16[s->length++] = c;
    } else if (c < 0x100) {
        s->str->u.str8[s->length++] = c;
    } else {
        if (stringBufferWiden(s, s->size))
            return -1;
        s->str->u.str16[s->length++] = c;
    }
    return 0;
}

/* 0 <= c <= 0xff */
int stringBufferPutc8(StringBuffer *s, uint32_t c)
{
    if (unlikely(s->length >= s->size)) {
        if (stringBufferReallocate(s, s->length + 1, c))
            return -1;
    }
    if (s->isWideChar) {
        s->str->u.str16[s->length++] = c;
    } else {
        s->str->u.str8[s->length++] = c;
    }
    return 0;
}

/* 0 <= c <= 0xffff */
int stringBufferPutc16(StringBuffer *s, uint32_t c)
{
    if (likely(s->length < s->size)) {
        if (s->isWideChar) {
            s->str->u.str16[s->length++] = c;
            return 0;
        } else if (c < 0x100) {
            s->str->u.str8[s->length++] = c;
            return 0;
        }
    }
    return stringBufferPutc16Slow(s, c);
}

int stringBufferPutcSlow(StringBuffer *s, uint32_t c)
{
    if (unlikely(c >= 0x10000)) {
        /* surrogate pair */
        if (stringBufferPutc16(s, getHiSurrogate(c)))
            return -1;
        c = getLoSurrogate(c);
    }
    return stringBufferPutc16(s, c);
}


int stringGetc(const JSString *p, int *pidx)
{
    int index, c, c1;
    index = *pidx;
    if (p->isWideChar) {
        c = p->u.str16[index++];
        if (isHiSurrogate(c) && index < p->length) {
            c1 = p->u.str16[index];
            if (isLoSurrogate(c1)) {
                c = fromSurrogate(c, c1);
                index++;
            }
        }
    } else {
        c = p->u.str8[index++];
    }
    *pidx = index;
    return c;
}

/* exported string helpers: caller must ensure val is a string */
int jsStringGetLength(JSValueConst value)
{
    return JS_VALUE_GET_STRING(value)->length;
}

int jsStringGetc(JSValueConst value, int *pidx)
{
    return stringGetc(JS_VALUE_GET_STRING(value), pidx);
}

JSValue jsSubtractStringValue(JSContext *context, JSValueConst value, int start, int end)
{
    return jsSubtractString(context, JS_VALUE_GET_STRING(value), start, end);
}

int stringBufferWrite8(StringBuffer *s, const uint8_t *p, int length)
{
    int i;

    if (s->length + length > s->size) {
        if (stringBufferReallocate(s, s->length + length, 0))
            return -1;
    }
    if (s->isWideChar) {
        for (i = 0; i < length; i++) {
            s->str->u.str16[s->length + i] = p[i];
        }
        s->length += length;
    } else {
        memcpy(&s->str->u.str8[s->length], p, length);
        s->length += length;
    }
    return 0;
}

static int stringBufferWrite16(StringBuffer *s, const uint16_t *p, int length)
{
    int c = 0, i;

    for (i = 0; i < length; i++) {
        c |= p[i];
    }
    if (s->length + length > s->size) {
        if (stringBufferReallocate(s, s->length + length, c))
            return -1;
    } else if (!s->isWideChar && c >= 0x100) {
        if (stringBufferWiden(s, s->size))
            return -1;
    }
    if (s->isWideChar) {
        memcpy(&s->str->u.str16[s->length], p, length << 1);
        s->length += length;
    } else {
        for (i = 0; i < length; i++) {
            s->str->u.str8[s->length + i] = p[i];
        }
        s->length += length;
    }
    return 0;
}

/* appending an ASCII string */
int stringBufferPuts8(StringBuffer *s, CString str)
{
    return stringBufferWrite8(s, (const uint8_t *)str.p, str.length);
}

int stringBufferConcat(StringBuffer *s, const JSString *p,
                                uint32_t from, uint32_t to)
{
    if (to <= from)
        return 0;
    if (p->isWideChar)
        return stringBufferWrite16(s, p->u.str16 + from, to - from);
    else
        return stringBufferWrite8(s, p->u.str8 + from, to - from);
}

int stringBufferConcatValue(StringBuffer *s, JSValueConst v)
{
    JSString *p;
    JSValue v1;
    int result;

    if (s->error_status) {
        /* prevent exception overload */
        return -1;
    }
    if (unlikely(v.tag() != JS_TAG_STRING)) {
        if (v.tag() == JS_TAG_STRING_ROPE) {
            JSStringRope *r = JS_VALUE_GET_STRING_ROPE(v);
            /* recursion is acceptable because the rope depth is bounded */
            if (stringBufferConcatValue(s, r->left))
                return -1;
            return stringBufferConcatValue(s, r->right);
        } else {
            v1 = s->context->ToString(v);
            if (JS_IsException(v1))
                return stringBufferSetError(s);
            p = JS_VALUE_GET_STRING(v1);
            result = stringBufferConcat(s, p, 0, p->length);
            s->context->FreeValue(v1);
            return result;
        }
    }
    p = JS_VALUE_GET_STRING(v);
    return stringBufferConcat(s, p, 0, p->length);
}

int stringBufferConcatValueFree(StringBuffer *s, JSValue v)
{
    JSString *p;
    int result;

    if (s->error_status) {
        /* prevent exception overload */
        s->context->FreeValue(v);
        return -1;
    }
    if (unlikely(v.tag() != JS_TAG_STRING)) {
        v = JS_ToStringFree(s->context, v);
        if (JS_IsException(v))
            return stringBufferSetError(s);
    }
    p = JS_VALUE_GET_STRING(v);
    result = stringBufferConcat(s, p, 0, p->length);
    s->context->FreeValue(v);
    return result;
}

int stringBufferFill(StringBuffer *s, int c, int count)
{
    /* XXX: optimize */
    if (s->length + count > s->size) {
        if (stringBufferReallocate(s, s->length + count, c))
            return -1;
    }
    while (count-- > 0) {
        if (stringBufferPutc16(s, c))
            return -1;
    }
    return 0;
}

JSValue stringBufferEnd(StringBuffer *s)
{
    JSString *str;
    str = s->str;
    if (s->error_status)
        return JS_EXCEPTION;
    if (s->length == 0) {
        s->context->Free(str);
        s->str = NULL;
        return s->context->AtomToString(JS_ATOM_empty_string);
    }
    if (s->length < s->size) {
        /* smaller size so js_realloc should not fail, but OK if it does */
        /* XXX: should add some slack to avoid unnecessary calls */
        /* XXX: might need to use malloc+free to ensure smaller size */
        str = (JSString *)s->context->runtime->Realloc(str, jsFlexSize(sizeof(JSString) + 1 - s->isWideChar, s->length, s->isWideChar ? 2 : 1));
        if (str == NULL)
            str = s->str;
        s->str = str;
    }
    if (!s->isWideChar)
        str->u.str8[s->length] = 0;
#ifdef DUMP_LEAKS
    listAddTail(&str->link, &s->context->runtime->stringList);
#endif
    str->isWideChar = s->isWideChar;
    str->length = s->length;
    s->str = NULL;
    return JS_MKPTR(JS_TAG_STRING, str);
}

/* create a string from a UTF-8 buffer */
JSValue JSContext::NewStringLen(const char *buffer, size_t bufferLength)
{
    JSContext *context = this;
    const uint8_t *p, *p_end, *pStart, *p_next;
    uint32_t c;
    StringBuffer bS, *b = &bS;
    size_t len1;

    pStart = (const uint8_t *)buffer;
    p_end = pStart + bufferLength;
    len1 = countAscii(pStart, bufferLength);
    p = pStart + len1;
    if (len1 > JS_STRING_LEN_MAX)
        return context->ThrowInternalError("string too long");
    if (p == p_end) {
        /* ASCII string */
        return jsNewString8Length(context, buffer, bufferLength);
    } else {
        if (stringBufferInitialize(context, b, bufferLength))
            goto fail;
        stringBufferWrite8(b, pStart, len1);
        while (p < p_end) {
            if (*p < 128) {
                stringBufferPutc8(b, *p++);
            } else {
                /* parse utf-8 sequence, return 0xFFFFFFFF for error */
                c = unicodeFromUtf8(p, p_end - p, &p_next);
                if (c < 0x10000) {
                    p = p_next;
                } else if (c <= 0x10FFFF) {
                    p = p_next;
                    /* surrogate pair */
                    stringBufferPutc16(b, getHiSurrogate(c));
                    c = getLoSurrogate(c);
                } else {
                    /* invalid char */
                    c = 0xfffd;
                    /* skip the invalid chars */
                    /* XXX: seems incorrect. Why not just use c = *p++; ? */
                    while (p < p_end && (*p >= 0x80 && *p < 0xc0))
                        p++;
                    if (p < p_end) {
                        p++;
                        while (p < p_end && (*p >= 0x80 && *p < 0xc0))
                            p++;
                    }
                }
                stringBufferPutc16(b, c);
            }
        }
    }
    return stringBufferEnd(b);

 fail:
    stringBufferFree(b);
    return JS_EXCEPTION;
}

JSValue JS_ConcatString3(JSContext *context, CString str1,
                                JSValue str2, CString str3)
{
    StringBuffer bS, *b = &bS;
    int len1, len3;
    JSString *p;

    if (unlikely(str2.tag() != JS_TAG_STRING)) {
        str2 = JS_ToStringFree(context, str2);
        if (JS_IsException(str2))
            goto fail;
    }
    p = JS_VALUE_GET_STRING(str2);
    len1 = str1.length;
    len3 = str3.length;

    if (stringBufferInit2(context, b, len1 + p->length + len3, p->isWideChar))
        goto fail;

    stringBufferWrite8(b, (const uint8_t *)str1.p, len1);
    stringBufferConcat(b, p, 0, p->length);
    stringBufferWrite8(b, (const uint8_t *)str3.p, len3);

    context->FreeValue(str2);
    return stringBufferEnd(b);

 fail:
    context->FreeValue(str2);
    return JS_EXCEPTION;
}

JSValue JSContext::NewAtomString(CString str)
{
    JSContext *context = this;
    JSAtom atom = context->NewAtom(str);
    if (atom == JS_ATOM_NULL)
        return JS_EXCEPTION;
    JSValue value = context->AtomToString(atom);
    context->FreeAtom(atom);
    return value;
}

/* return (NULL, 0) if exception. */
/* return pointer into a JSString with a live ref_count */
/* If cesu8 is false, a WTF-8 string is returned (UTF-8 with lone
   surrogates if they are not in a pair). If cesu8 is true, paired or
   unpaired surrogates are encoded. */
const char *JSContext::ToCStringLen2(size_t *plen, JSValueConst val1, BOOL cesu8)
{
    JSContext *context = this;
    JSValue value;
    JSString *str, *str_new;
    int position, length, c, c1;
    uint8_t *q;

    if (val1.tag() != JS_TAG_STRING) {
        value = context->ToString(val1);
        if (JS_IsException(value))
            goto fail;
    } else {
        value = context->DupValue(val1);
    }

    str = JS_VALUE_GET_STRING(value);
    length = str->length;
    if (!str->isWideChar) {
        const uint8_t *source = str->u.str8;
        int count;

        /* count the number of non-ASCII characters */
        /* Scanning the whole string is required for ASCII strings,
           and computing the number of non-ASCII bytes is less expensive
           than testing each byte, hence this method is faster for ASCII
           strings, which is the most common case.
         */
        count = 0;
        for (position = 0; position < length; position++) {
            count += source[position] >> 7;
        }
        if (count == 0) {
            if (plen)
                *plen = length;
            return (const char *)source;
        }
        str_new = jsAllocateString(context, length + count, 0);
        if (!str_new)
            goto fail;
        q = str_new->u.str8;
        for (position = 0; position < length; position++) {
            c = source[position];
            if (c < 0x80) {
                *q++ = c;
            } else {
                *q++ = (c >> 6) | 0xc0;
                *q++ = (c & 0x3f) | 0x80;
            }
        }
    } else {
        const uint16_t *source = str->u.str16;
        /* Allocate 3 bytes per 16 bit code point. Surrogate pairs may
           produce 4 bytes but use 2 code points.
         */
        str_new = jsAllocateString(context, length * 3, 0);
        if (!str_new)
            goto fail;
        q = str_new->u.str8;
        position = 0;
        while (position < length) {
            c = source[position++];
            if (c < 0x80) {
                *q++ = c;
            } else {
                if (isHiSurrogate(c)) {
                    if (position < length && !cesu8) {
                        c1 = source[position];
                        if (isLoSurrogate(c1)) {
                            position++;
                            c = fromSurrogate(c, c1);
                        } else {
                            /* Keep unmatched surrogate code points */
                            /* c = 0xfffd; */ /* error */
                        }
                    } else {
                        /* Keep unmatched surrogate code points */
                        /* c = 0xfffd; */ /* error */
                    }
                }
                q += unicodeToUtf8(q, c);
            }
        }
    }

    *q = '\0';
    str_new->length = q - str_new->u.str8;
    context->FreeValue(value);
    if (plen)
        *plen = str_new->length;
    return (const char *)str_new->u.str8;
 fail:
    context->FreeValue(value);
    if (plen)
        *plen = 0;
    return NULL;
}

/* return an exception if the string contains a '\0' character */
const char *JSContext::ToCStringNZ(JSValueConst val1)
{
    JSContext *context = this;
    size_t length;
    const char *str = context->ToCStringLen(&length, val1);
    if (str && strlen(str) != length) {
        context->FreeCString(str);
        context->ThrowRangeError("string contains embedded null character");
        return NULL;
    }
    return str;
}

void JSContext::FreeCString(const char *pointer)
{
    JSContext *context = this;
    JSString *p;
    if (!pointer)
        return;
    /* purposely removing constness */
    p = containerOf(pointer, JSString, u);
    context->FreeValue(JS_MKPTR(JS_TAG_STRING, p));
}

static int memcmp168(const uint16_t *src1, const uint8_t *src2, int length)
{
    int c, i;
    for(i = 0; i < length; i++) {
        c = src1[i] - src2[i];
        if (c != 0)
            return c;
    }
    return 0;
}

static int memcmp16(const uint16_t *src1, const uint16_t *src2, int length)
{
    int c, i;
    for(i = 0; i < length; i++) {
        c = src1[i] - src2[i];
        if (c != 0)
            return c;
    }
    return 0;
}

static int jsStringMemcmp(const JSString *p1, int pos1, const JSString *p2,
                            int pos2, int length)
{
    int result;

    if (likely(!p1->isWideChar)) {
        if (likely(!p2->isWideChar))
            result = memcmp(p1->u.str8 + pos1, p2->u.str8 + pos2, length);
        else
            result = -memcmp168(p2->u.str16 + pos2, p1->u.str8 + pos1, length);
    } else {
        if (!p2->isWideChar)
            result = memcmp168(p1->u.str16 + pos1, p2->u.str8 + pos2, length);
        else
            result = memcmp16(p1->u.str16 + pos1, p2->u.str16 + pos2, length);
    }
    return result;
}

static BOOL jsStringEq(JSContext *context,
                         const JSString *p1, const JSString *p2)
{
    if (p1->length != p2->length)
        return FALSE;
    if (p1 == p2)
        return TRUE;
    return jsStringMemcmp(p1, 0, p2, 0, p1->length) == 0;
}

/* return < 0, 0 or > 0 */
int jsStringCompare(JSContext *context,
                             const JSString *p1, const JSString *p2)
{
    int result, length;
    length = minimumInt(p1->length, p2->length);
    result = jsStringMemcmp(p1, 0, p2, 0, length);
    if (result == 0) {
        if (p1->length == p2->length)
            result = 0;
        else if (p1->length < p2->length)
            result = -1;
        else
            result = 1;
    }
    return result;
}

static void copyStr16(uint16_t *destination, const JSString *p, int offset, int length)
{
    if (p->isWideChar) {
        memcpy(destination, p->u.str16 + offset, length * 2);
    } else {
        const uint8_t *src1 = p->u.str8 + offset;
        int i;

        for(i = 0; i < length; i++)
            destination[i] = src1[i];
    }
}

static JSValue JS_ConcatString1(JSContext *context,
                                const JSString *p1, const JSString *p2)
{
    JSString *p;
    uint32_t length;
    int isWideChar;

    length = p1->length + p2->length;
    if (length > JS_STRING_LEN_MAX)
        return context->ThrowInternalError("string too long");
    isWideChar = p1->isWideChar | p2->isWideChar;
    p = jsAllocateString(context, length, isWideChar);
    if (!p)
        return JS_EXCEPTION;
    if (!isWideChar) {
        memcpy(p->u.str8, p1->u.str8, p1->length);
        memcpy(p->u.str8 + p1->length, p2->u.str8, p2->length);
        p->u.str8[length] = '\0';
    } else {
        copyStr16(p->u.str16, p1, 0, p1->length);
        copyStr16(p->u.str16 + p1->length, p2, 0, p2->length);
    }
    return JS_MKPTR(JS_TAG_STRING, p);
}

static BOOL JS_ConcatStringInPlace(JSContext *context, JSString *p1, JSValueConst op2) {
    if (op2.tag() == JS_TAG_STRING) {
        JSString *p2 = JS_VALUE_GET_STRING(op2);
        size_t size1;

        if (p2->length == 0)
            return TRUE;
        if (jsRegisterCode(p1)->ref_count != 1 || p1->atomType != 0)
            return FALSE;
        size1 = context->UsableSize(p1);
        if (p1->isWideChar) {
            if (size1 >= sizeof(*p1) + ((p1->length + p2->length) << 1)) {
                if (p2->isWideChar) {
                    memcpy(p1->u.str16 + p1->length, p2->u.str16, p2->length << 1);
                    p1->length += p2->length;
                    return TRUE;
                } else {
                    size_t i;
                    for (i = 0; i < p2->length; i++) {
                        p1->u.str16[p1->length++] = p2->u.str8[i];
                    }
                    return TRUE;
                }
            }
        } else if (!p2->isWideChar) {
            if (size1 >= sizeof(*p1) + p1->length + p2->length + 1) {
                memcpy(p1->u.str8 + p1->length, p2->u.str8, p2->length);
                p1->length += p2->length;
                p1->u.str8[p1->length] = '\0';
                return TRUE;
            }
        }
    }
    return FALSE;
}

static JSValue JS_ConcatString2(JSContext *context, JSValue op1, JSValue op2)
{
    JSValue returnValue;
    JSString *p1, *p2;
    p1 = JS_VALUE_GET_STRING(op1);
    if (JS_ConcatStringInPlace(context, p1, op2)) {
        context->FreeValue(op2);
        return op1;
    }
    p2 = JS_VALUE_GET_STRING(op2);
    returnValue = JS_ConcatString1(context, p1, p2);
    context->FreeValue(op1);
    context->FreeValue(op2);
    return returnValue;
}

/* Return the character at position 'idx'. 'val' must be a string or rope */
static int stringRopeGet(JSValueConst value, uint32_t index)
{
    if (value.tag() == JS_TAG_STRING) {
        return stringGet(JS_VALUE_GET_STRING(value), index);
    } else {
        JSStringRope *r = JS_VALUE_GET_STRING_ROPE(value);
        uint32_t length;
        if (r->left.tag() == JS_TAG_STRING)
            length = JS_VALUE_GET_STRING(r->left)->length;
        else
            length = JS_VALUE_GET_STRING_ROPE(r->left)->length;
        if (index < length)
            return stringRopeGet(r->left, index);
        else
            return stringRopeGet(r->right, index - length);
    }
}

typedef struct {
    JSValueConst stack[JS_STRING_ROPE_MAX_DEPTH];
    int stackLength;
} JSStringRopeIter;

static void stringRopeIteratorInitialize(JSStringRopeIter *s, JSValueConst value)
{
    s->stackLength = 0;
    s->stack[s->stackLength++] = value;
}

/* iterate thru a rope and return the strings in order */
static JSString *stringRopeIteratorNext(JSStringRopeIter *s)
{
    JSValueConst value;
    JSStringRope *r;

    if (s->stackLength == 0)
        return NULL;
    value = s->stack[--s->stackLength];
    for(;;) {
        if (value.tag() == JS_TAG_STRING)
            return JS_VALUE_GET_STRING(value);
        r = JS_VALUE_GET_STRING_ROPE(value);
        assert(s->stackLength < JS_STRING_ROPE_MAX_DEPTH);
        s->stack[s->stackLength++] = r->right;
        value = r->left;
    }
}

static uint32_t stringRopeGetLength(JSValueConst value)
{
    if (value.tag() == JS_TAG_STRING)
        return JS_VALUE_GET_STRING(value)->length;
    else
        return JS_VALUE_GET_STRING_ROPE(value)->length;
}

static int jsStringRopeCompare(JSContext *context, JSValueConst op1,
                                  JSValueConst op2, BOOL eqOnly)
{
    uint32_t len1, len2, length, pos1, pos2, l;
    int result;
    JSStringRopeIter it1, it2;
    JSString *p1, *p2;
    
    len1 = stringRopeGetLength(op1);
    len2 = stringRopeGetLength(op2);
    /* no need to go further for equality test if
       different length */
    if (eqOnly && len1 != len2)
        return 1; 
    length = minimumUint32(len1, len2);
    stringRopeIteratorInitialize(&it1, op1);
    stringRopeIteratorInitialize(&it2, op2);
    p1 = stringRopeIteratorNext(&it1);
    p2 = stringRopeIteratorNext(&it2);
    pos1 = 0;
    pos2 = 0;
    while (length != 0) {
        l = minimumUint32(p1->length - pos1, p2->length - pos2);
        l = minimumUint32(l, length);
        result = jsStringMemcmp(p1, pos1, p2, pos2, l);
        if (result != 0)
            return result;
        length -= l;
        pos1 += l;
        if (pos1 >= p1->length) {
            p1 = stringRopeIteratorNext(&it1);
            pos1 = 0;
        }
        pos2 += l;
        if (pos2 >= p2->length) {
            p2 = stringRopeIteratorNext(&it2);
            pos2 = 0;
        }
    }

    if (len1 == len2)
        result = 0;
    else if (len1 < len2)
        result = -1;
    else
        result = 1;
    return result;
}

/* 'rope' must be a rope. return a string and modify the rope so that
   it won't need to be linearized again. */
static JSValue jsLinearizeStringRope(JSContext *context, JSValue rope)
{
    StringBuffer bS, *b = &bS;
    JSStringRope *r;
    JSValue returnValue;
    
    r = JS_VALUE_GET_STRING_ROPE(rope);

    /* check whether it is already linearized */
    if (r->right.tag() == JS_TAG_STRING &&
        JS_VALUE_GET_STRING(r->right)->length == 0) {
        returnValue = context->DupValue(r->left);
        context->FreeValue(rope);
        return returnValue;
    }
    if (stringBufferInit2(context, b, r->length, r->isWideChar))
        goto fail;
    if (stringBufferConcatValue(b, rope))
        goto fail;
    returnValue = stringBufferEnd(b);
    if (jsRegisterCode(r)->ref_count > 1) {
        /* update the rope so that it won't need to be linearized again */
        context->FreeValue(r->left);
        context->FreeValue(r->right);
        r->left = context->DupValue(returnValue);
        r->right = context->AtomToString(JS_ATOM_empty_string);
    }
    context->FreeValue(rope);
    return returnValue;
 fail:
    context->FreeValue(rope);
    return JS_EXCEPTION;
}

static JSValue jsRebalanceeStringRope(JSContext *context, JSValueConst rope);

/* op1 and op2 must be strings or string ropes */
static JSValue jsNewStringRope(JSContext *context, JSValue op1, JSValue op2)
{
    uint32_t length;
    int isWideChar, depth;
    JSStringRope *r;
    JSValue result;
    
    if (op1.tag() == JS_TAG_STRING) {
        JSString *p1 = JS_VALUE_GET_STRING(op1);
        length = p1->length;
        isWideChar = p1->isWideChar;
        depth = 0;
    } else {
        JSStringRope *r1 = JS_VALUE_GET_STRING_ROPE(op1);
        length = r1->length;
        isWideChar = r1->isWideChar;
        depth = r1->depth;
    }

    if (op2.tag() == JS_TAG_STRING) {
        JSString *p2 = JS_VALUE_GET_STRING(op2);
        length += p2->length;
        isWideChar |= p2->isWideChar;
    } else {
        JSStringRope *r2 = JS_VALUE_GET_STRING_ROPE(op2);
        length += r2->length;
        isWideChar |= r2->isWideChar;
        depth = maximumInt(depth, r2->depth);
    }
    if (length > JS_STRING_LEN_MAX) {
        context->ThrowInternalError("string too long");
        goto fail;
    }
    r = (JSStringRope *)context->Malloc(sizeof(*r));
    if (!r)
        goto fail;
    jsRegisterCode(r)->ref_count = 1;
    r->length = length;
    r->isWideChar = isWideChar;
    r->depth = depth + 1;
    r->left = op1;
    r->right = op2;
    result = JS_MKPTR(JS_TAG_STRING_ROPE, r);
    if (r->depth > JS_STRING_ROPE_MAX_DEPTH) {
        JSValue res2;
#ifdef DUMP_ROPE_REBALANCE
        printf("rebalance: initial depth=%d\n", r->depth);
#endif
        res2 = jsRebalanceeStringRope(context, result);
#ifdef DUMP_ROPE_REBALANCE
        if (res2.tag() == JS_TAG_STRING_ROPE) 
            printf("rebalance: final depth=%d\n", JS_VALUE_GET_STRING_ROPE(res2)->depth);
#endif
        context->FreeValue(result);
        return res2;
    } else {
        return result;
    }
 fail:
    context->FreeValue(op1);
    context->FreeValue(op2);
    return JS_EXCEPTION;
}

#define ROPE_N_BUCKETS 44

/* Fibonacii numbers starting from F_2 */
static const uint32_t ropeBucketLength[ROPE_N_BUCKETS] = {
          1,          2,          3,          5,
          8,         13,         21,         34,
         55,         89,        144,        233,
        377,        610,        987,       1597,
       2584,       4181,       6765,      10946,
      17711,      28657,      46368,      75025,
     121393,     196418,     317811,     514229,
     832040,    1346269,    2178309,    3524578,
    5702887,    9227465,   14930352,   24157817,
   39088169,   63245986,  102334155,  165580141,
  267914296,  433494437,  701408733, 1134903170, /* > JS_STRING_LEN_MAX */
};

static int jsRebalanceeStringRopeRec(JSContext *context, JSValue *buckets,
                                          JSValueConst value)
{
    if (value.tag() == JS_TAG_STRING) {
        JSString *p = JS_VALUE_GET_STRING(value);
        uint32_t length, i;
        JSValue a, b;
        
        length = p->length;
        if (length == 0)
            return 0; /* nothing to do */
        /* find the bucket i so that rope_bucket_len[i] <= len <
           rope_bucket_len[i + 1] and concatenate the ropes in the
           buckets before */
        a = JS_NULL;
        i = 0;
        while (length >= ropeBucketLength[i + 1]) {
            b = buckets[i];
            if (!JS_IsNull(b)) {
                buckets[i] = JS_NULL;
                if (JS_IsNull(a)) {
                    a = b;
                } else {
                    a = jsNewStringRope(context, b, a);
                    if (JS_IsException(a))
                        return -1;
                }
            }
            i++;
        }
        if (!JS_IsNull(a)) {
            a = jsNewStringRope(context, a, context->DupValue(value));
            if (JS_IsException(a))
                return -1;
        } else {
            a = context->DupValue(value);
        }
        while (!JS_IsNull(buckets[i])) {
            a = jsNewStringRope(context, buckets[i], a);
            buckets[i] = JS_NULL;
            if (JS_IsException(a))
                return -1;
            i++;
        }
        buckets[i] = a;
    } else {
        JSStringRope *r = JS_VALUE_GET_STRING_ROPE(value);
        jsRebalanceeStringRopeRec(context, buckets, r->left);
        jsRebalanceeStringRopeRec(context, buckets, r->right);
    }
    return 0;
}

/* Return a new rope which is balanced. Algorithm from "Ropes: an
   Alternative to Strings", Hans-J. Boehm, Russ Atkinson and Michael
   Plass. */
static JSValue jsRebalanceeStringRope(JSContext *context, JSValueConst rope)
{
    JSValue buckets[ROPE_N_BUCKETS], a, b;
    int i;
    
    for(i = 0; i < ROPE_N_BUCKETS; i++)
        buckets[i] = JS_NULL;
    if (jsRebalanceeStringRopeRec(context, buckets, rope))
        goto fail;
    a = JS_NULL;
    for(i = 0; i < ROPE_N_BUCKETS; i++) {
        b = buckets[i];
        if (!JS_IsNull(b)) {
            buckets[i] = JS_NULL;
            if (JS_IsNull(a)) {
                a = b;
            } else {
                a = jsNewStringRope(context, b, a);
                if (JS_IsException(a))
                    goto fail;
            }
        }
    }
    /* fail safe */
    if (JS_IsNull(a))
        return context->AtomToString(JS_ATOM_empty_string);
    else
        return a;
 fail:
    for(i = 0; i < ROPE_N_BUCKETS; i++) {
        context->FreeValue(buckets[i]);
    }
    return JS_EXCEPTION;
}

/* op1 and op2 are converted to strings. For convenience, op1 or op2 =
   JS_EXCEPTION are accepted and return JS_EXCEPTION.  */
JSValue JS_ConcatString(JSContext *context, JSValue op1, JSValue op2)
{
    JSString *p1, *p2;

    if (unlikely(op1.tag() != JS_TAG_STRING &&
                 op1.tag() != JS_TAG_STRING_ROPE)) {
        op1 = JS_ToStringFree(context, op1);
        if (JS_IsException(op1)) {
            context->FreeValue(op2);
            return JS_EXCEPTION;
        }
    }
    if (unlikely(op2.tag() != JS_TAG_STRING &&
                 op2.tag() != JS_TAG_STRING_ROPE)) {
        op2 = JS_ToStringFree(context, op2);
        if (JS_IsException(op2)) {
            context->FreeValue(op1);
            return JS_EXCEPTION;
        }
    }

    /* normal concatenation for short strings */
    if (op2.tag() == JS_TAG_STRING) {
        p2 = JS_VALUE_GET_STRING(op2);
        if (p2->length == 0) {
            context->FreeValue(op2);
            return op1;
        }
        if (p2->length <= JS_STRING_ROPE_SHORT_LEN) {
            if (op1.tag() == JS_TAG_STRING) {
                p1 = JS_VALUE_GET_STRING(op1);
                if (p1->length <= JS_STRING_ROPE_SHORT2_LEN) {
                    return JS_ConcatString2(context, op1, op2);
                } else {
                    return jsNewStringRope(context, op1, op2);
                }
            } else {
                JSStringRope *r1;
                r1 = JS_VALUE_GET_STRING_ROPE(op1);
                if (r1->right.tag() == JS_TAG_STRING &&
                    JS_VALUE_GET_STRING(r1->right)->length <= JS_STRING_ROPE_SHORT_LEN) {
                    JSValue value, returnValue;
                    value = JS_ConcatString2(context, context->DupValue(r1->right), op2);
                    if (JS_IsException(value)) {
                        context->FreeValue(op1);
                        return JS_EXCEPTION;
                    }
                    returnValue = jsNewStringRope(context, context->DupValue(r1->left), value);
                    context->FreeValue(op1);
                    return returnValue;
                }
            }
        }
    } else if (op1.tag() == JS_TAG_STRING) {
        JSStringRope *r2;
        p1 = JS_VALUE_GET_STRING(op1);
        if (p1->length == 0) {
            context->FreeValue(op1);
            return op2;
        }
        r2 = JS_VALUE_GET_STRING_ROPE(op2);
        if (r2->left.tag() == JS_TAG_STRING &&
            JS_VALUE_GET_STRING(r2->left)->length <= JS_STRING_ROPE_SHORT_LEN) {
            JSValue value, returnValue;
            value = JS_ConcatString2(context, op1, context->DupValue(r2->left));
            if (JS_IsException(value)) {
                context->FreeValue(op2);
                return JS_EXCEPTION;
            }
            returnValue = jsNewStringRope(context, value, context->DupValue(r2->right));
            context->FreeValue(op2);
            return returnValue;
        }
    }
    return jsNewStringRope(context, op1, op2);
}
