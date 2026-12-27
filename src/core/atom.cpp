/*
 * QuickJS Javascript Engine
 *
 * atoms
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

/* JSAtom support */

#define JS_ATOM_MAX_INT (JS_ATOM_TAG_INT - 1)
#define JS_ATOM_MAX     ((1U << 30) - 1)

/* return the max count from the hash size */
#define JS_ATOM_COUNT_RESIZE(n) ((n) * 2)

static inline BOOL __JS_AtomIsConst(JSAtom v)
{
#if defined(DUMP_LEAKS) && DUMP_LEAKS > 1
        return (int32_t)v <= 0;
#else
        return (int32_t)v < JS_ATOM_END;
#endif
}


static inline JSAtom __JS_AtomFromUInt32(uint32_t v)
{
    return v | JS_ATOM_TAG_INT;
}


static inline int isNumber(int c)
{
    return c >= '0' && c <= '9';
}

/* return TRUE if the string is a number n with 0 <= n <= 2^32-1 */
static inline BOOL isNumberString(uint32_t *pval, const JSString *p)
{
    uint32_t n;
    uint64_t n64;
    int c, i, length;

    length = p->length;
    if (length == 0 || length > 10)
        return FALSE;
    c = stringGet(p, 0);
    if (isNumber(c)) {
        if (c == '0') {
            if (length != 1)
                return FALSE;
            n = 0;
        } else {
            n = c - '0';
            for(i = 1; i < length; i++) {
                c = stringGet(p, i);
                if (!isNumber(c))
                    return FALSE;
                n64 = (uint64_t)n * 10 + (c - '0');
                if ((n64 >> 32) != 0)
                    return FALSE;
                n = n64;
            }
        }
        *pval = n;
        return TRUE;
    } else {
        return FALSE;
    }
}

/* XXX: could use faster version ? */
static inline uint32_t hashString8(const uint8_t *str, size_t length, uint32_t h)
{
    size_t i;

    for(i = 0; i < length; i++)
        h = h * 263 + str[i];
    return h;
}

static inline uint32_t hashString16(const uint16_t *str,
                                     size_t length, uint32_t h)
{
    size_t i;

    for(i = 0; i < length; i++)
        h = h * 263 + str[i];
    return h;
}

uint32_t hashString(const JSString *str, uint32_t h)
{
    if (str->isWideChar)
        h = hashString16(str->u.str16, str->length, h);
    else
        h = hashString8(str->u.str8, str->length, h);
    return h;
}

uint32_t hashStringRope(JSValueConst value, uint32_t h)
{
    if (value.tag() == JS_TAG_STRING) {
        return hashString(JS_VALUE_GET_STRING(value), h);
    } else {
        JSStringRope *r = JS_VALUE_GET_STRING_ROPE(value);
        h = hashStringRope(r->left, h);
        return hashStringRope(r->right, h);
    }
}

int JSRuntime::ResizeAtomHash(int newHashSize)
{
    JSRuntime *runtime = this;
    JSAtomStruct *p;
    uint32_t newHashMask, h, i, hashNext1, j, *newHash;

    assert((newHashSize & (newHashSize - 1)) == 0); /* power of two */
    newHashMask = newHashSize - 1;
    newHash = (uint32_t *)runtime->Mallocz(jsArraySize(newHashSize, sizeof(runtime->atomHash[0])));
    if (!newHash)
        return -1;
    for(i = 0; i < runtime->atomHashSize; i++) {
        h = runtime->atomHash[i];
        while (h != 0) {
            p = runtime->atomArray[h];
            hashNext1 = p->hashNext;
            /* add in new hash table */
            j = p->hash & newHashMask;
            p->hashNext = newHash[j];
            newHash[j] = h;
            h = hashNext1;
        }
    }
    runtime->Free(runtime->atomHash);
    runtime->atomHash = newHash;
    runtime->atomHashSize = newHashSize;
    runtime->atomCountResize = JS_ATOM_COUNT_RESIZE(newHashSize);
    //    rt->DumpAtoms();
    return 0;
}

int JSRuntime::InitAtoms()
{
    JSRuntime *runtime = this;
    int i, length, atomType;
    const char *p;

    runtime->atomHashSize = 0;
    runtime->atomHash = NULL;
    runtime->atomCount = 0;
    runtime->atomSize = 0;
    runtime->atomFreeIndex = 0;
    if (runtime->ResizeAtomHash(512))     /* there are at least 504 predefined atoms */
        return -1;

    p = jsAtomInitialize;
    for(i = 1; i < JS_ATOM_END; i++) {
        if (i == JS_ATOM_Private_brand)
            atomType = JS_ATOM_TYPE_PRIVATE;
        else if (i >= JS_ATOM_Symbol_toPrimitive)
            atomType = JS_ATOM_TYPE_SYMBOL;
        else
            atomType = JS_ATOM_TYPE_STRING;
        length = strlen(p);
        if (__JS_NewAtomInit(runtime, p, length, atomType) == JS_ATOM_NULL)
            return -1;
        p = p + length + 1;
    }
    return 0;
}

JSAtom JSRuntime::DupAtom(JSAtom v)
{
    JSRuntime *runtime = this;
    JSAtomStruct *p;

    if (!__JS_AtomIsConst(v)) {
        p = runtime->atomArray[v];
        jsRegisterCode(p)->ref_count++;
    }
    return v;
}

JSAtom JSContext::DupAtom(JSAtom v)
{
    JSContext *context = this;
    JSRuntime *runtime;
    JSAtomStruct *p;

    if (!__JS_AtomIsConst(v)) {
        runtime = context->runtime;
        p = runtime->atomArray[v];
        jsRegisterCode(p)->ref_count++;
    }
    return v;
}

static JSAtomKindEnum JS_AtomGetKind(JSContext *context, JSAtom v)
{
    JSRuntime *runtime;
    JSAtomStruct *p;

    runtime = context->runtime;
    if (__JS_AtomIsTaggedInt(v))
        return JSAtomKindEnum::JS_ATOM_KIND_STRING;
    p = runtime->atomArray[v];
    switch(p->atomType) {
    case JS_ATOM_TYPE_STRING:
        return JSAtomKindEnum::JS_ATOM_KIND_STRING;
    case JS_ATOM_TYPE_GLOBAL_SYMBOL:
        return JSAtomKindEnum::JS_ATOM_KIND_SYMBOL;
    case JS_ATOM_TYPE_SYMBOL:
        if (p->hash == JS_ATOM_HASH_PRIVATE)
            return JSAtomKindEnum::JS_ATOM_KIND_PRIVATE;
        else
            return JSAtomKindEnum::JS_ATOM_KIND_SYMBOL;
    default:
        context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "JS_AtomGetKind: unhandled atom_type");
        return JSAtomKindEnum::JS_ATOM_KIND_STRING;
    }
}

static BOOL JS_AtomIsString(JSContext *context, JSAtom v)
{
    return JS_AtomGetKind(context, v) == JSAtomKindEnum::JS_ATOM_KIND_STRING;
}

JSAtom JSRuntime::GetAtomIndex(JSAtomStruct *p)
{
    JSRuntime *runtime = this;
    uint32_t i = p->hashNext;  /* atom_index */
    if (p->atomType != JS_ATOM_TYPE_SYMBOL) {
        JSAtomStruct *p1;

        i = runtime->atomHash[p->hash & (runtime->atomHashSize - 1)];
        p1 = runtime->atomArray[i];
        while (p1 != p) {
            assert(i != 0);
            i = p1->hashNext;
            p1 = runtime->atomArray[i];
        }
    }
    return i;
}

/* string case (internal). Return JS_ATOM_NULL if error. 'str' is
   freed. */
static JSAtom __JS_NewAtom(JSRuntime *runtime, JSString *str, int atomType)
{
    uint32_t h, h1, i;
    JSAtomStruct *p;
    int length;

#if 0
    printf("__JS_NewAtom: ");  runtime->DumpString(str); printf("\n");
#endif
    if (atomType < JS_ATOM_TYPE_SYMBOL) {
        /* str is not NULL */
        if (str->atomType == atomType) {
            /* str is the atom, return its index */
            i = runtime->GetAtomIndex(str);
            /* reduce string refcount and increase atom's unless constant */
            if (__JS_AtomIsConst(i))
                jsRegisterCode(str)->ref_count--;
            return i;
        }
        /* try and locate an already registered atom */
        length = str->length;
        h = hashString(str, atomType);
        h &= JS_ATOM_HASH_MASK;
        h1 = h & (runtime->atomHashSize - 1);
        i = runtime->atomHash[h1];
        while (i != 0) {
            p = runtime->atomArray[i];
            if (p->hash == h &&
                p->atomType == atomType &&
                p->length == length &&
                jsStringMemcmp(p, 0, str, 0, length) == 0) {
                if (!__JS_AtomIsConst(i))
                    jsRegisterCode(p)->ref_count++;
                goto done;
            }
            i = p->hashNext;
        }
    } else {
        h1 = 0; /* avoid warning */
        if (atomType == JS_ATOM_TYPE_SYMBOL) {
            h = 0;
        } else {
            h = JS_ATOM_HASH_PRIVATE;
            atomType = JS_ATOM_TYPE_SYMBOL;
        }
    }

    if (runtime->atomFreeIndex == 0) {
        /* allow new atom entries */
        uint32_t new_size, start;
        JSAtomStruct **new_array;

        /* alloc new with size progression 3/2:
           4 6 9 13 19 28 42 63 94 141 211 316 474 711 1066 1599 2398 3597 5395 8092
           preallocating space for predefined atoms (at least 504).
         */
        new_size = maximumInt(711, runtime->atomSize * 3 / 2);
        if (new_size > JS_ATOM_MAX)
            goto fail;
        /* XXX: should use realloc2 to use slack space */
        new_array = (JSAtomStruct **)runtime->Realloc(runtime->atomArray, jsArraySize(new_size, sizeof(*new_array)));
        if (!new_array)
            goto fail;
        /* Note: the atom 0 is not used */
        start = runtime->atomSize;
        if (start == 0) {
            /* JS_ATOM_NULL entry */
            p = (JSAtomStruct *)runtime->Mallocz(sizeof(JSAtomStruct));
            if (!p) {
                runtime->Free(new_array);
                goto fail;
            }
            jsRegisterCode(p)->ref_count = 1;  /* not refcounted */
            p->atomType = JS_ATOM_TYPE_SYMBOL;
#ifdef DUMP_LEAKS
            listAddTail(&p->link, &runtime->stringList);
#endif
            new_array[0] = p;
            runtime->atomCount++;
            start = 1;
        }
        runtime->atomSize = new_size;
        runtime->atomArray = new_array;
        runtime->atomFreeIndex = start;
        for(i = start; i < new_size; i++) {
            uint32_t next;
            if (i == (new_size - 1))
                next = 0;
            else
                next = i + 1;
            runtime->atomArray[i] = atomSetFree(next);
        }
    }

    if (str) {
        if (str->atomType == 0) {
            p = str;
            p->atomType = atomType;
        } else {
            p = (JSAtomStruct *)runtime->Malloc(jsFlexSize(sizeof(JSString) + 1 - str->isWideChar, str->length, str->isWideChar ? 2 : 1));
            if (unlikely(!p))
                goto fail;
            jsRegisterCode(p)->ref_count = 1;
            p->isWideChar = str->isWideChar;
            p->length = str->length;
#ifdef DUMP_LEAKS
            listAddTail(&p->link, &runtime->stringList);
#endif
            memcpy(p->u.str8, str->u.str8, (str->length << str->isWideChar) +
                   1 - str->isWideChar);
            runtime->FreeString(str);
        }
    } else {
        p = (JSAtomStruct *)runtime->Malloc(sizeof(JSAtomStruct)); /* empty wide string */
        if (!p)
            return JS_ATOM_NULL;
        jsRegisterCode(p)->ref_count = 1;
        p->isWideChar = 1;    /* Hack to represent NULL as a JSString */
        p->length = 0;
#ifdef DUMP_LEAKS
        listAddTail(&p->link, &runtime->stringList);
#endif
    }

    /* use an already free entry */
    i = runtime->atomFreeIndex;
    runtime->atomFreeIndex = atomGetFree(runtime->atomArray[i]);
    runtime->atomArray[i] = p;

    p->hash = h;
    p->hashNext = i;   /* atom_index */
    p->atomType = atomType;

    runtime->atomCount++;

    if (atomType != JS_ATOM_TYPE_SYMBOL) {
        p->hashNext = runtime->atomHash[h1];
        runtime->atomHash[h1] = i;
        if (unlikely(runtime->atomCount >= runtime->atomCountResize))
            runtime->ResizeAtomHash(runtime->atomHashSize * 2);
    }

    //    rt->DumpAtoms();
    return i;

 fail:
    i = JS_ATOM_NULL;
 done:
    if (str)
        runtime->FreeString(str);
    return i;
}

/* only works with zero terminated 8 bit strings */
static JSAtom __JS_NewAtomInit(JSRuntime *runtime, const char *str, int length,
                               int atomType)
{
    JSString *p;
    p = runtime->AllocString(length, 0);
    if (!p)
        return JS_ATOM_NULL;
    memcpy(p->u.str8, str, length);
    p->u.str8[length] = '\0';
    return __JS_NewAtom(runtime, p, atomType);
}

/* Warning: str must be ASCII only */
static JSAtom __JS_FindAtom(JSRuntime *runtime, const char *str, size_t length,
                            int atomType)
{
    uint32_t h, h1, i;
    JSAtomStruct *p;

    h = hashString8((const uint8_t *)str, length, JS_ATOM_TYPE_STRING);
    h &= JS_ATOM_HASH_MASK;
    h1 = h & (runtime->atomHashSize - 1);
    i = runtime->atomHash[h1];
    while (i != 0) {
        p = runtime->atomArray[i];
        if (p->hash == h &&
            p->atomType == JS_ATOM_TYPE_STRING &&
            p->length == length &&
            p->isWideChar == 0 &&
            memcmp(p->u.str8, str, length) == 0) {
            if (!__JS_AtomIsConst(i))
                jsRegisterCode(p)->ref_count++;
            return i;
        }
        i = p->hashNext;
    }
    return JS_ATOM_NULL;
}

void JSRuntime::FreeAtomStruct(JSAtomStruct *p)
{
    JSRuntime *runtime = this;
#if 0   /* JS_ATOM_NULL is not refcounted: __JS_AtomIsConst() includes 0 */
    if (unlikely(i == JS_ATOM_NULL)) {
        jsRegisterCode(p)->ref_count = INT32_MAX / 2;
        return;
    }
#endif
    uint32_t i = p->hashNext;  /* atom_index */
    if (p->atomType != JS_ATOM_TYPE_SYMBOL) {
        JSAtomStruct *p0, *p1;
        uint32_t h0;

        h0 = p->hash & (runtime->atomHashSize - 1);
        i = runtime->atomHash[h0];
        p1 = runtime->atomArray[i];
        if (p1 == p) {
            runtime->atomHash[h0] = p1->hashNext;
        } else {
            for(;;) {
                assert(i != 0);
                p0 = p1;
                i = p1->hashNext;
                p1 = runtime->atomArray[i];
                if (p1 == p) {
                    p0->hashNext = p1->hashNext;
                    break;
                }
            }
        }
    }
    /* insert in free atom list */
    runtime->atomArray[i] = atomSetFree(runtime->atomFreeIndex);
    runtime->atomFreeIndex = i;
    /* free the string structure */
#ifdef DUMP_LEAKS
    listDel(&p->link);
#endif
    if (p->atomType == JS_ATOM_TYPE_SYMBOL &&
        p->hash != JS_ATOM_HASH_PRIVATE && p->hash != 0) {
        /* live weak references are still present on this object: keep
           it */
    } else {
        runtime->Free(p);
    }
    runtime->atomCount--;
    assert(runtime->atomCount >= 0);
}

static void __JS_FreeAtom(JSRuntime *runtime, uint32_t i)
{
    JSAtomStruct *p;

    p = runtime->atomArray[i];
    if (--jsRegisterCode(p)->ref_count > 0)
        return;
    runtime->FreeAtomStruct(p);
}

/* Warning: 'p' is freed */
static JSAtom JS_NewAtomStr(JSContext *context, JSString *p)
{
    JSRuntime *runtime = context->runtime;
    uint32_t n;
    if (isNumberString(&n, p)) {
        if (n <= JS_ATOM_MAX_INT) {
            runtime->FreeString(p);
            return __JS_AtomFromUInt32(n);
        }
    }
    /* XXX: should generate an exception */
    return __JS_NewAtom(runtime, p, JS_ATOM_TYPE_STRING);
}

/* XXX: optimize */
static size_t countAscii(const uint8_t *buffer, size_t length)
{
    const uint8_t *p, *p_end;
    p = buffer;
    p_end = buffer + length;
    while (p < p_end && *p < 128)
        p++;
    return p - buffer;
}

/* str is UTF-8 encoded */
JSAtom JSContext::NewAtomLen(const char *str, size_t length)
{
    JSContext *context = this;
    JSValue value;

    if (length == 0 ||
        (!isDigit(*str) &&
         countAscii((const uint8_t *)str, length) == length)) {
        JSAtom atom = __JS_FindAtom(context->runtime, str, length, JS_ATOM_TYPE_STRING);
        if (atom)
            return atom;
    }
    value = context->NewStringLen(str, length);
    if (JS_IsException(value))
        return JS_ATOM_NULL;
    return JS_NewAtomStr(context, JS_VALUE_GET_STRING(value));
}

JSAtom JSContext::NewAtom(CString str)
{
    JSContext *context = this;
    return context->NewAtomLen(str.p, str.length);
}

JSAtom JSContext::NewAtomUInt32(uint32_t n)
{
    JSContext *context = this;
    if (n <= JS_ATOM_MAX_INT) {
        return __JS_AtomFromUInt32(n);
    } else {
        char buffer[11];
        JSValue value;
        size_t length;
        length = u32toa(buffer, n);
        value = jsNewString8Length(context, buffer, length);
        if (JS_IsException(value))
            return JS_ATOM_NULL;
        return __JS_NewAtom(context->runtime, JS_VALUE_GET_STRING(value),
                            JS_ATOM_TYPE_STRING);
    }
}

static JSAtom JS_NewAtomInt64(JSContext *context, int64_t n)
{
    if ((uint64_t)n <= JS_ATOM_MAX_INT) {
        return __JS_AtomFromUInt32((uint32_t)n);
    } else {
        char buffer[24];
        JSValue value;
        size_t length;
        length = i64toa(buffer, n);
        value = jsNewString8Length(context, buffer, length);
        if (JS_IsException(value))
            return JS_ATOM_NULL;
        return __JS_NewAtom(context->runtime, JS_VALUE_GET_STRING(value),
                            JS_ATOM_TYPE_STRING);
    }
}

/* 'p' is freed */
JSValue JS_NewSymbolInternal(JSContext *context, JSString *p, int atomType)
{
    JSRuntime *runtime = context->runtime;
    JSAtom atom;
    atom = __JS_NewAtom(runtime, p, atomType);
    if (atom == JS_ATOM_NULL)
        return context->ThrowOutOfMemory();
    return JS_MKPTR(JS_TAG_SYMBOL, runtime->atomArray[atom]);
}

/* description is UTF-8 encoded or NULL */
JSValue JSContext::NewSymbol(CString description, BOOL isGlobal)
{
    JSContext *context = this;
    JSValue str;
    int atomType;
    
    if (description.p == NULL) {
        if (!isGlobal) {
            /* Local symbol without description: Symbol() */
            return JS_NewSymbolInternal(context, NULL, JS_ATOM_TYPE_SYMBOL);
        }
        /* Global symbol without description: Symbol.for() 
           Per ES spec, ToString(undefined) becomes "undefined" */
        description = CSTR("undefined");    
    }
    str = context->NewString(description);
    if (JS_IsException(str))
        return JS_EXCEPTION;
    atomType = isGlobal ? JS_ATOM_TYPE_GLOBAL_SYMBOL : JS_ATOM_TYPE_SYMBOL;
    return JS_NewSymbolInternal(context, JS_VALUE_GET_STRING(str), atomType);
}

/* descr must be a non-numeric string atom */
static JSValue JS_NewSymbolFromAtom(JSContext *context, JSAtom descr,
                                    int atomType)
{
    JSRuntime *runtime = context->runtime;
    JSString *p;

    assert(!__JS_AtomIsTaggedInt(descr));
    assert(descr < runtime->atomSize);
    p = runtime->atomArray[descr];
    context->DupValue(JS_MKPTR(JS_TAG_STRING, p));
    return JS_NewSymbolInternal(context, p, atomType);
}


/* Should only be used for debug. */
const char *JSRuntime::AtomGetStr(char *buffer, int buf_size, JSAtom atom)
{
    JSRuntime *runtime = this;
    if (__JS_AtomIsTaggedInt(atom)) {
        snprintf(buffer, buf_size, "%u", __JS_AtomToUInt32(atom));
    } else {
        JSAtomStruct *p;
        assert(atom < runtime->atomSize);
        if (atom == JS_ATOM_NULL) {
            snprintf(buffer, buf_size, "<null>");
        } else {
            int i, c;
            char *q;
            JSString *str;

            q = buffer;
            p = runtime->atomArray[atom];
            assert(!atomIsFree(p));
            str = p;
            if (str) {
                if (!str->isWideChar) {
                    /* special case ASCII strings */
                    c = 0;
                    for(i = 0; i < str->length; i++) {
                        c |= str->u.str8[i];
                    }
                    if (c < 0x80)
                        return (const char *)str->u.str8;
                }
                for(i = 0; i < str->length; i++) {
                    c = stringGet(str, i);
                    if ((q - buffer) >= buf_size - UTF8_CHAR_LEN_MAX)
                        break;
                    if (c < 128) {
                        *q++ = c;
                    } else {
                        q += unicodeToUtf8((uint8_t *)q, c);
                    }
                }
            }
            *q = '\0';
        }
    }
    return buffer;
}

const char *JS_AtomGetStr(JSContext *context, char *buffer, int buf_size, JSAtom atom)
{
    return context->runtime->AtomGetStr(buffer, buf_size, atom);
}

static JSValue __JS_AtomToValue(JSContext *context, JSAtom atom, BOOL forceString)
{
    char buffer[ATOM_GET_STR_BUF_SIZE];

    if (__JS_AtomIsTaggedInt(atom)) {
        size_t length = u32toa(buffer, __JS_AtomToUInt32(atom));
        return jsNewString8Length(context, buffer, length);
    } else {
        JSRuntime *runtime = context->runtime;
        JSAtomStruct *p;
        assert(atom < runtime->atomSize);
        p = runtime->atomArray[atom];
        if (p->atomType == JS_ATOM_TYPE_STRING) {
            goto returnValueString;
        } else if (forceString) {
            if (p->length == 0 && p->isWideChar != 0) {
                /* no description string */
                p = runtime->atomArray[JS_ATOM_empty_string];
            }
        returnValueString:
            return context->DupValue(JS_MKPTR(JS_TAG_STRING, p));
        } else {
            return context->DupValue(JS_MKPTR(JS_TAG_SYMBOL, p));
        }
    }
}

JSValue JSContext::AtomToValue(JSAtom atom)
{
    JSContext *context = this;
    return __JS_AtomToValue(context, atom, FALSE);
}

JSValue JSContext::AtomToString(JSAtom atom)
{
    JSContext *context = this;
    return __JS_AtomToValue(context, atom, TRUE);
}

/* return TRUE if the atom is an array index (i.e. 0 <= index <=
   2^32-2 and return its value */
static BOOL JS_AtomIsArrayIndex(JSContext *context, uint32_t *pval, JSAtom atom)
{
    if (__JS_AtomIsTaggedInt(atom)) {
        *pval = __JS_AtomToUInt32(atom);
        return TRUE;
    } else {
        JSRuntime *runtime = context->runtime;
        JSAtomStruct *p;
        uint32_t value;

        assert(atom < runtime->atomSize);
        p = runtime->atomArray[atom];
        if (p->atomType == JS_ATOM_TYPE_STRING &&
            isNumberString(&value, p) && value != -1) {
            *pval = value;
            return TRUE;
        } else {
            *pval = 0;
            return FALSE;
        }
    }
}

/* This test must be fast if atom is not a numeric index (e.g. a
   method name). Return JS_UNDEFINED if not a numeric
   index. JS_EXCEPTION can also be returned. */
static JSValue JS_AtomIsNumericIndex1(JSContext *context, JSAtom atom)
{
    JSRuntime *runtime = context->runtime;
    JSAtomStruct *p1;
    JSString *p;
    int c, returnValue;
    JSValue number, str;

    if (__JS_AtomIsTaggedInt(atom))
        return context->NewInt32(__JS_AtomToUInt32(atom));
    assert(atom < runtime->atomSize);
    p1 = runtime->atomArray[atom];
    if (p1->atomType != JS_ATOM_TYPE_STRING)
        return JS_UNDEFINED;
    switch(atom) {
    case JS_ATOM_minus_zero:
        return __JS_NewFloat64(context, -0.0);
    case JS_ATOM_Infinity:
        return __JS_NewFloat64(context, INFINITY);
    case JS_ATOM_minus_Infinity:
        return __JS_NewFloat64(context, -INFINITY);
    case JS_ATOM_NaN:
        return __JS_NewFloat64(context, NAN);
    default:
        break;
    }
    p = p1;
    if (p->length == 0)
        return JS_UNDEFINED;
    c = stringGet(p, 0);
    if (!isNumber(c) && c != '-')
        return JS_UNDEFINED;
    /* this is ECMA CanonicalNumericIndexString primitive */
    number = JS_ToNumber(context, JS_MKPTR(JS_TAG_STRING, p));
    if (JS_IsException(number))
        return number;
    str = context->ToString(number);
    if (JS_IsException(str)) {
        context->FreeValue(number);
        return str;
    }
    returnValue = jsStringEq(context, p, JS_VALUE_GET_STRING(str));
    context->FreeValue(str);
    if (returnValue) {
        return number;
    } else {
        context->FreeValue(number);
        return JS_UNDEFINED;
    }
}

/* return -1 if exception or TRUE/FALSE */
static int JS_AtomIsNumericIndex(JSContext *context, JSAtom atom)
{
    JSValue number;
    number = JS_AtomIsNumericIndex1(context, atom);
    if (likely(JS_IsUndefined(number)))
        return FALSE;
    if (JS_IsException(number))
        return -1;
    context->FreeValue(number);
    return TRUE;
}

void JSContext::FreeAtom(JSAtom v)
{
    JSContext *context = this;
    if (!__JS_AtomIsConst(v))
        __JS_FreeAtom(context->runtime, v);
}

void JSRuntime::FreeAtom(JSAtom v)
{
    JSRuntime *runtime = this;
    if (!__JS_AtomIsConst(v))
        __JS_FreeAtom(runtime, v);
}

/* return TRUE if 'v' is a symbol with a string description */
static BOOL JS_AtomSymbolHasDescription(JSContext *context, JSAtom v)
{
    JSRuntime *runtime;
    JSAtomStruct *p;

    runtime = context->runtime;
    if (__JS_AtomIsTaggedInt(v))
        return FALSE;
    p = runtime->atomArray[v];
    return (((p->atomType == JS_ATOM_TYPE_SYMBOL &&
              p->hash != JS_ATOM_HASH_PRIVATE) ||
             p->atomType == JS_ATOM_TYPE_GLOBAL_SYMBOL) &&
            !(p->length == 0 && p->isWideChar != 0));
}

/* free with JS_FreeCString() */
const char *JSContext::AtomToCStringLen(size_t *plen, JSAtom atom)
{
    JSContext *context = this;
    JSValue str;
    const char *cstr;

    str = context->AtomToString(atom);
    if (JS_IsException(str)) {
        if (plen)
            *plen = 0;
        return NULL;
    }
    cstr = context->ToCStringLen(plen, str);
    context->FreeValue(str);
    return cstr;
}

/* return a string atom containing name concatenated with str1 */
static JSAtom jsAtomConcatString(JSContext *context, JSAtom name, const char *str1)
{
    JSValue str;
    JSAtom atom;
    const char *cstr;
    char *cstr2;
    size_t length, len1;

    str = context->AtomToString(name);
    if (JS_IsException(str))
        return JS_ATOM_NULL;
    cstr = context->ToCStringLen(&length, str);
    if (!cstr)
        goto fail;
    len1 = strlen(str1);
    cstr2 = (char *)context->Malloc(length + len1 + 1);
    if (!cstr2)
        goto fail;
    memcpy(cstr2, cstr, length);
    memcpy(cstr2 + length, str1, len1);
    cstr2[length + len1] = '\0';
    atom = context->NewAtomLen(cstr2, length + len1);
    context->Free(cstr2);
    context->FreeCString(cstr);
    context->FreeValue(str);
    return atom;
 fail:
    context->FreeCString(cstr);
    context->FreeValue(str);
    return JS_ATOM_NULL;
}

static JSAtom jsAtomConcatNumber(JSContext *context, JSAtom name, uint32_t n)
{
    char buffer[16];
    size_t length;
    length = u32toa(buffer, n);
    buffer[length] = '\0';
    return jsAtomConcatString(context, name, buffer);
}

