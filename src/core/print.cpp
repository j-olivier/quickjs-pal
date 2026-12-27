/*
 * QuickJS Javascript Engine
 *
 * value printing
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

static void jsPutc(JSPrintValueState *s, char c)
{
    s->writeFunction(s->writeOpaque, &c, 1);
}

static void jsPuts(JSPrintValueState *s, CString str)
{
    s->writeFunction(s->writeOpaque, str.p, str.length);
}

static void __attribute__((format(printf, 2, 3))) jsPrintf(JSPrintValueState *s, const char *format, ...)
{
    va_list ap;
    char buffer[256];
    
    va_start(ap, format);
    vsnprintf(buffer, sizeof(buffer), format, ap);
    va_end(ap);
    s->writeFunction(s->writeOpaque, buffer, strlen(buffer));
}

static void jsPrintFloat64(JSPrintValueState *s, double d)
{
    JSDTOATempMem dtoaMemory;
    char buffer[32];
    int length;
    length = jsDtoa(buffer, d, 10, 0, JS_DTOA_FORMAT_FREE | JS_DTOA_MINUS_ZERO, &dtoaMemory);
    s->writeFunction(s->writeOpaque, buffer, length);
}

static uint32_t printableStringLength(JSValueConst value)
{
    if (value.tag() == JS_TAG_STRING) {
        JSString *p = JS_VALUE_GET_STRING(value);
        return p->length;
    } else if (value.tag() == JS_TAG_STRING_ROPE) {
        JSStringRope *r = (JSStringRope *)value.asPointer();
        return r->length;
    } else {
        return 0;
    }
}

/* pretty print the first 'len' characters of 'p' */
static void jsPrintString1(JSPrintValueState *s, JSString *p, int length, int sep)
{
    uint8_t buffer[UTF8_CHAR_LEN_MAX];
    int l, i, c, c1;

    for(i = 0; i < length; i++) {
        c = stringGet(p, i);
        switch(c) {
        case '\t':
            c = 't';
            goto quote;
        case '\r':
            c = 'r';
            goto quote;
        case '\n':
            c = 'n';
            goto quote;
        case '\b':
            c = 'b';
            goto quote;
        case '\f':
            c = 'f';
            goto quote;
        case '\\':
        quote:
            jsPutc(s, '\\');
            jsPutc(s, c);
            break;
        default:
            if (c == sep)
                goto quote;
            if (c >= 32 && c <= 126) {
                jsPutc(s, c);
            } else if (c < 32 || 
                       (c >= 0x7f && c <= 0x9f)) {
            escape:
                jsPrintf(s, "\\u%04x", c);
            } else {
                if (isHiSurrogate(c)) {
                    if ((i + 1) >= length)
                        goto escape;
                    c1 = stringGet(p, i + 1);
                    if (!isLoSurrogate(c1))
                        goto escape;
                    i++;
                    c = fromSurrogate(c, c1);
                } else if (isLoSurrogate(c)) {
                    goto escape;
                }
                l = unicodeToUtf8(buffer, c);
                s->writeFunction(s->writeOpaque, (char *)buffer, l);
            }
            break;
        }
    }
}

static void jsPrintStringRec(JSPrintValueState *s, JSValueConst value,
                                int sep, uint32_t position)
{
    if (value.tag() == JS_TAG_STRING) {
        JSString *p = JS_VALUE_GET_STRING(value);
        uint32_t length;
        if (position < s->options.maximumStringLength) {
            length = minimumUint32(p->length, s->options.maximumStringLength - position);
            jsPrintString1(s, p, length, sep);
        }
    } else if (value.tag() == JS_TAG_STRING_ROPE) {
        JSStringRope *r = (JSStringRope *)value.asPointer();
        jsPrintStringRec(s, r->left, sep, position);
        jsPrintStringRec(s, r->right, sep, position + printableStringLength(r->left));
    } else {
        jsPrintf(s, "<invalid string tag %d>", (int)value.tag());
    }
}

static void jsPrintString(JSPrintValueState *s, JSValueConst value)
{
    int sep;
    if (s->options.rawDump && value.tag() == JS_TAG_STRING) {
        JSString *p = JS_VALUE_GET_STRING(value);
        jsPrintf(s, "%d", jsRegisterCode(p)->ref_count);
        sep = (jsRegisterCode(p)->ref_count == 1) ? '\"' : '\'';
    } else {
        sep = '\"';
    }
    jsPutc(s, sep);
    jsPrintStringRec(s, value, sep, 0);
    jsPutc(s, sep);
    if (printableStringLength(value) > s->options.maximumStringLength) {
        uint32_t n = printableStringLength(value) - s->options.maximumStringLength;
        jsPrintf(s, "... %u more character%s", n, n > 1 ? "s" : "");
    }
}

static void jsPrintRawString(JSPrintValueState *s, JSValueConst value)
{
    const char *cstr;
    size_t length;
    cstr = s->context->ToCStringLen(&length, value);
    if (cstr) {
        s->writeFunction(s->writeOpaque, cstr, length);
        s->context->FreeCString(cstr);
    }
}

static BOOL isAsciiIdentifier(const JSString *p)
{
    int i, c;

    if (p->length == 0)
        return FALSE;
    for(i = 0; i < p->length; i++) {
        c = stringGet(p, i);
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c == '_' || c == '$') || (c >= '0' && c <= '9' && i > 0)))
            return FALSE;
    }
    return TRUE;
}

static void jsPrintAtom2(JSPrintValueState *s, JSAtom atom, BOOL isPropertyName)
{
    int i;
    if (__JS_AtomIsTaggedInt(atom)) {
        jsPrintf(s, "%u", __JS_AtomToUInt32(atom));
    } else if (atom == JS_ATOM_NULL) {
        jsPuts(s, CSTR("<null>"));
    } else {
        assert(atom < s->runtime->atomSize);
        JSString *p;
        p = s->runtime->atomArray[atom];
        if (p->atomType == JS_ATOM_TYPE_GLOBAL_SYMBOL ||
            p->atomType == JS_ATOM_TYPE_SYMBOL) {
            if (isPropertyName)
                jsPutc(s, '[');
            jsPuts(s, CSTR("Symbol(\""));
            jsPrintString1(s, p, p->length, '\"');
            jsPuts(s, CSTR("\")"));
            if (isPropertyName)
                jsPutc(s, ']');
        } else if (isAsciiIdentifier(p)) {
            for(i = 0; i < p->length; i++) {
                jsPutc(s, stringGet(p, i));
            }
        } else {
            jsPutc(s, '"');
            jsPrintString1(s, p, p->length, '\"');
            jsPutc(s, '"');
        }
    }
}

void jsPrintAtom(JSPrintValueState *s, JSAtom atom)
{
    jsPrintAtom2(s, atom, FALSE);
}

/* return 0 if invalid length */
static uint32_t jsPrintArrayGetLength(JSObject *p)
{
    JSProperty *propertySlot;
    JSShapeProperty *shapeProperty;
    JSValueConst value;

    shapeProperty = findOwnProperty(&propertySlot, p, JS_ATOM_length);
    if (!shapeProperty)
        return 0;
    if ((shapeProperty->flags & JS_PROP_TMASK) != JS_PROP_NORMAL)
        return 0;
    value = propertySlot->u.value;
    switch(value.normTag()) {
    case JS_TAG_INT:
        return value.as_int();
    case JS_TAG_FLOAT64:
        return (uint32_t)value.asFloat64();
    default:
        return 0;
    }
}

static void jsPrintComma(JSPrintValueState *s, int *pcommaState)
{
    switch(*pcommaState) {
    case 0:
        break;
    case 1:
        jsPrintf(s, ", ");
        break;
    case 2:
        jsPrintf(s, " { ");
        break;
    }
    *pcommaState = 1;
}

static void jsPrintMoreItems(JSPrintValueState *s, int *pcommaState,
                                uint32_t n)
{
    jsPrintComma(s, pcommaState);
    jsPrintf(s, "... %u more item%s", n, n > 1 ? "s" : "");
}

/* similar to js_regexp_toString() but without side effect */
static void jsPrintRegexp(JSPrintValueState *s, JSObject *p1)
{
    JSRegExp *re = &p1->u.regexp;
    JSString *p;
    int i, n, c, c2, bra, flags;
    static const char regexpFlags[] = { 'g', 'i', 'm', 's', 'u', 'y', 'd', 'v' };

    if (!re->pattern || !re->bytecode) {
        /* the regexp fields are zeroed at init */
        jsPuts(s, CSTR("[uninitialized_regexp]"));
        return;
    }
    p = re->pattern;
    jsPutc(s, '/');
    if (p->length == 0) {
        jsPuts(s, CSTR("(?:)"));
    } else {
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
            jsPutc(s, c);
            if (c2 >= 0)
                jsPutc(s, c2);
        }
    }
    jsPutc(s, '/');

    flags = lreGetFlags(re->bytecode->u.str8);
    for(i = 0; i < countof(regexpFlags); i++) {
        if ((flags >> i) & 1) {
            jsPutc(s, regexpFlags[i]);
        }
    }
}

/* similar to js_error_toString() but without side effect */
static void jsPrintError(JSPrintValueState *s, JSObject *p)
{
    const char *str;
    size_t length;
    JSValueConst stack;
    
    str = getPropertyString(s->context, JS_MKPTR(JS_TAG_OBJECT, p), JS_ATOM_name);
    if (!str) {
        jsPuts(s, CSTR("Error"));
    } else {
        jsPuts(s, CString::FromNul(str, CSTRING_MAX_LEN));
        s->context->FreeCString(str);
    }
    
    str = getPropertyString(s->context, JS_MKPTR(JS_TAG_OBJECT, p), JS_ATOM_message);
    if (str && str[0] != '\0') {
        jsPuts(s, CSTR(": "));
        jsPuts(s, CString::FromNul(str, CSTRING_MAX_LEN));
    }
    s->context->FreeCString(str);

    /* dump the stack if present */
    stack = p->u.objectData;
    if (JS_IsString(stack)) {
        str = s->context->ToCString(stack);
        if (str) {
            jsPutc(s, '\n');
            
            /* XXX: should remove the last '\n' in stack as
               v8. SpiderMonkey does not do it */
            length = strlen(str);
            if (length > 0 && str[length - 1] == '\n')
                length--;
            s->writeFunction(s->writeOpaque, str, length);
            
            s->context->FreeCString(str);
        }
    }
}

uint32_t mapGetSize(JSMapState *s)
{
    return s->recordTotal - s->deletedRecordCount;
}

static void jsPrintObject(JSPrintValueState *s, JSObject *p)
{
    JSRuntime *runtime = s->runtime;
    JSShape *shape;
    JSShapeProperty *shapeProperty;
    JSProperty *propertySlot;
    int commaState;
    BOOL is_array;
    uint32_t i;
    
    commaState = 0;
    is_array = FALSE;
    if (p->class_id == JS_CLASS_ARRAY) {
        is_array = TRUE;
        jsPrintf(s, "[ ");
        /* XXX: print array like properties even if not fast array */
        if (p->fastArray) {
            uint32_t length, n, len1;
            length = jsPrintArrayGetLength(p);

            len1 = minimumUint32(p->u.array.count, s->options.maximumItemCount);
            for(i = 0; i < len1; i++) {
                jsPrintComma(s, &commaState);
                jsPrintValue(s, p->u.array.u.values[i]);
            }
            if (len1 < p->u.array.count)
                jsPrintMoreItems(s, &commaState, p->u.array.count - len1);
            if (p->u.array.count < length) {
                n = length - p->u.array.count;
                jsPrintComma(s, &commaState);
                jsPrintf(s, "<%u empty item%s>", n, n > 1 ? "s" : "");
            }
        }
    } else if (p->class_id >= JS_CLASS_UINT8C_ARRAY && p->class_id <= JS_CLASS_FLOAT64_ARRAY) {
        uint32_t size = 1 << typedArraySizeLog2(p->class_id);
        uint32_t len1;
        int64_t v;

        jsPrintAtom(s, runtime->classArray[p->class_id].class_name);
        jsPrintf(s, "(%u) [ ", p->u.array.count);
        
        is_array = TRUE;
        len1 = minimumUint32(p->u.array.count, s->options.maximumItemCount);
        for(i = 0; i < len1; i++) {
            const uint8_t *pointer = p->u.array.u.uint8Pointer + i * size;
            jsPrintComma(s, &commaState);
            switch(p->class_id) {
            case JS_CLASS_UINT8C_ARRAY:
            case JS_CLASS_UINT8_ARRAY:
                v = *pointer;
                goto typedArrayInt64;
            case JS_CLASS_INT8_ARRAY:
                v = *(int8_t *)pointer;
                goto typedArrayInt64;
            case JS_CLASS_INT16_ARRAY:
                v = *(int16_t *)pointer;
                goto typedArrayInt64;
            case JS_CLASS_UINT16_ARRAY:
                v = *(uint16_t *)pointer;
                goto typedArrayInt64;
            case JS_CLASS_INT32_ARRAY:
                v = *(int32_t *)pointer;
                goto typedArrayInt64;
            case JS_CLASS_UINT32_ARRAY:
                v = *(uint32_t *)pointer;
                goto typedArrayInt64;
            case JS_CLASS_BIG_INT64_ARRAY:
                v = *(int64_t *)pointer;
            typedArrayInt64:
                jsPrintf(s, "%" PRId64, v);
                break;
            case JS_CLASS_BIG_UINT64_ARRAY:
                jsPrintf(s, "%" PRIu64, *(uint64_t *)pointer);
                break;
            case JS_CLASS_FLOAT16_ARRAY:
                jsPrintFloat64(s, fromfp16(*(uint16_t *)pointer));
                break;
            case JS_CLASS_FLOAT32_ARRAY:
                jsPrintFloat64(s, *(float *)pointer);
                break;
            case JS_CLASS_FLOAT64_ARRAY:
                jsPrintFloat64(s, *(double *)pointer);
                break;
            }
        }
        if (len1 < p->u.array.count)
            jsPrintMoreItems(s, &commaState, p->u.array.count - len1);
    } else if (p->class_id == JS_CLASS_BYTECODE_FUNCTION ||
               (runtime->classArray[p->class_id].call != NULL &&
                p->class_id != JS_CLASS_PROXY)) {
        jsPrintf(s, "[Function");
        /* XXX: allow dump without ctx */
        if (!s->options.rawDump && s->context) {
            const char *functionNameString;
            jsPutc(s, ' ');
            functionNameString = getPropertyString(s->context, JS_MKPTR(JS_TAG_OBJECT, p), JS_ATOM_name);
            if (!functionNameString || functionNameString[0] == '\0')
                jsPuts(s, CSTR("(anonymous)"));
            else
                jsPuts(s, CString::FromNul(functionNameString, CSTRING_MAX_LEN));
            s->context->FreeCString(functionNameString);
        }
        jsPrintf(s, "]");
        commaState = 2;
    } else if (p->class_id == JS_CLASS_MAP || p->class_id == JS_CLASS_SET) {
        JSMapState *ms = (JSMapState *)p->u.opaque;
        uint32_t j, recordCount;
        
        if (!ms)
            goto defaultObject;
        jsPrintAtom(s, runtime->classArray[p->class_id].class_name);
        recordCount = mapGetSize(ms);
        jsPrintf(s, "(%u) { ", recordCount);
        i = 0;
        for(j = 0; j < ms->recordTotal; j++) {
            JSMapRecord *mr = &ms->records[j];
            if (JS_IsUninitialized(mr->key))
                continue;
            jsPrintComma(s, &commaState);
            jsPrintValue(s, mr->key);
            if (p->class_id == JS_CLASS_MAP) {
                jsPrintf(s, " => ");
                jsPrintValue(s, mr->value);
            }
            i++;
            if (i >= s->options.maximumItemCount)
                break;
        }
        if (i < recordCount)
            jsPrintMoreItems(s, &commaState, recordCount - i);
    } else if (p->class_id == JS_CLASS_REGEXP && s->context) {
        jsPrintRegexp(s, p);
        commaState = 2;
    } else if (p->class_id == JS_CLASS_DATE && s->context) {
        /* get_date_string() has no side effect */
        JSValue str = getDateString(s->context, JS_MKPTR(JS_TAG_OBJECT, p), 0, NULL, 0x23); /* toISOString() */
        if (JS_IsException(str))
            goto defaultObject;
        jsPrintRawString(s, str);
        s->runtime->FreeValue(str);
        commaState = 2;
    } else if (p->class_id == JS_CLASS_ERROR && s->context) {
        jsPrintError(s, p);
        commaState = 2;
    } else {
        defaultObject:
        if (p->class_id != JS_CLASS_OBJECT) {
            jsPrintAtom(s, runtime->classArray[p->class_id].class_name);
            jsPrintf(s, " ");
        }
        jsPrintf(s, "{ ");
    }
    
    shape = p->shape; /* the shape can be NULL while freeing an object */
    if (shape) {
        uint32_t j;
        
        j = 0;
        for(i = 0, shapeProperty = getShapeProperty(shape); i < shape->prop_count; i++, shapeProperty++) {
            if (shapeProperty->atom != JS_ATOM_NULL) {
                if (!(shapeProperty->flags & JS_PROP_ENUMERABLE) &&
                    !s->options.showHidden) {
                    continue;
                }
                if (j < s->options.maximumItemCount) {
                    propertySlot = &p->property[i];
                    jsPrintComma(s, &commaState);
                    jsPrintAtom2(s, shapeProperty->atom, TRUE);
                    jsPrintf(s, ": ");
                    
                    /* XXX: autoinit property */
                    if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_GETSET) {
                        if (s->options.rawDump) {
                            jsPrintf(s, "[Getter %p Setter %p]",
                                    propertySlot->u.getset->getter, propertySlot->u.getset->setter);
                        } else {
                            if (propertySlot->u.getset->getter && propertySlot->u.getset->setter) {
                                jsPrintf(s, "[Getter/Setter]");
                            } else if (propertySlot->u.getset->setter) {
                                jsPrintf(s, "[Setter]");
                            } else {
                                jsPrintf(s, "[Getter]");
                            }
                        }
                    } else if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_VARREF) {
                        if (s->options.rawDump) {
                            jsPrintf(s, "[varref %p]", (void *)propertySlot->u.variableReference);
                        } else {
                            jsPrintValue(s, *propertySlot->u.variableReference->pvalue);
                        }
                    } else if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT) {
                        if (s->options.rawDump) {
                            jsPrintf(s, "[autoinit %p %d %p]",
                                    (void *)jsAutoinitGetRealm(propertySlot),
                                    (int)jsAutoinitGetId(propertySlot),
                                    (void *)propertySlot->u.initialize->opaque);
                        } else {
                            /* XXX: could autoinit but need to restart
                               the iteration */
                            jsPrintf(s, "[autoinit]");
                        }
                    } else {
                        jsPrintValue(s, propertySlot->u.value);
                    }
                }
                j++;
            }
        }
        if (j > s->options.maximumItemCount)
            jsPrintMoreItems(s, &commaState, j - s->options.maximumItemCount);
    }
    if (s->options.rawDump && jsClassHasBytecode(p->class_id)) {
        JSFunctionBytecode *b = p->u.func.functionBytecode;
        if (b->closureVariableCount) {
            JSVarRef **variableReferences;
            variableReferences = p->u.func.variableReferences;
            
            jsPrintComma(s, &commaState);
            jsPrintf(s, "[[Closure]]: [");
            for(i = 0; i < b->closureVariableCount; i++) {
                if (i != 0)
                    jsPrintf(s, ", ");
                jsPrintValue(s, variableReferences[i]->value);
            }
            jsPrintf(s, " ]");
        }
        if (p->u.func.home_object) {
            jsPrintComma(s, &commaState);
            jsPrintf(s, "[[HomeObject]]: ");
            jsPrintValue(s, JS_MKPTR(JS_TAG_OBJECT, p->u.func.home_object));
        }
    }

    if (!is_array) {
        if (commaState != 2) {
            jsPrintf(s, " }");
        }
    } else {
        jsPrintf(s, " ]");
    }
}

static int jsPrintStackIndex(JSPrintValueState *s, JSObject *p)
{
    int i;
    for(i = 0; i < s->level; i++)
        if (s->printStack[i] == p)
            return i;
    return -1;
}

static void jsPrintValue(JSPrintValueState *s, JSValueConst value)
{
    uint32_t tag = value.normTag();
    const char *str;

    switch((int)(tag)) {
    case JS_TAG_INT:
        jsPrintf(s, "%d", value.as_int());
        break;
    case JS_TAG_BOOL:
        if (value.asBool())
            str = "true";
        else
            str = "false";
        goto printString;
    case JS_TAG_NULL:
        str = "null";
        goto printString;
    case JS_TAG_EXCEPTION:
        str = "exception";
        goto printString;
    case JS_TAG_UNINITIALIZED:
        str = "uninitialized";
        goto printString;
    case JS_TAG_UNDEFINED:
        str = "undefined";
    printString:
        jsPuts(s, CString::FromNul(str, CSTRING_MAX_LEN));
        break;
    case JS_TAG_FLOAT64:
        jsPrintFloat64(s, value.asFloat64());
        break;
    case JS_TAG_SHORT_BIG_INT:
        jsPrintf(s, "%" PRId64 "n", (int64_t)value.asShortBigInt());
        break;
    case JS_TAG_BIG_INT:
        if (!s->options.rawDump && s->context) {
            JSValue str = jsBigintToString(s->context, value);
            if (JS_IsException(str))
                goto rawBigint;
            jsPrintRawString(s, str);
            jsPutc(s, 'n');
            s->runtime->FreeValue(str);
        } else {
            JSBigInt *p;
            int sgn, i;
        rawBigint:
            p = (JSBigInt *)value.asPointer();
            /* In order to avoid allocations we just dump the limbs */
            sgn = jsBigintSign(p);
            if (sgn)
                jsPrintf(s, "BigInt.asIntN(%d,", p->length * JS_LIMB_BITS);
            jsPrintf(s, "0x");
            for(i = p->length - 1; i >= 0; i--) {
                if (i != p->length - 1)
                    jsPutc(s, '_');
#if JS_LIMB_BITS == 32
                jsPrintf(s, "%08x", p->tab[i]);
#else
                jsPrintf(s, "%016" PRIx64, p->tab[i]);
#endif
            }
            jsPutc(s, 'n');
            if (sgn)
                jsPutc(s, ')');
        }
        break;
    case JS_TAG_STRING:
    case JS_TAG_STRING_ROPE:
        if (s->options.rawDump && tag == JS_TAG_STRING_ROPE) {
            JSStringRope *r = JS_VALUE_GET_STRING_ROPE(value);
            jsPrintf(s, "[rope len=%d depth=%d]", r->length, r->depth);
        } else {
            jsPrintString(s, value);
        }
        break;
    case JS_TAG_FUNCTION_BYTECODE:
        {
            JSFunctionBytecode *b = (JSFunctionBytecode *)value.asPointer();
            jsPuts(s, CSTR("[bytecode "));
            jsPrintAtom(s, b->func_name);
            jsPutc(s, ']');
        }
        break;
    case JS_TAG_OBJECT:
        {
            JSObject *p = JS_VALUE_GET_OBJ(value);
            int index;
            index = jsPrintStackIndex(s, p);
            if (index >= 0) {
                jsPrintf(s, "[circular %d]", index);
            } else if (s->level < s->options.max_depth) {
                s->printStack[s->level++] = p;
                jsPrintObject(s, JS_VALUE_GET_OBJ(value));
                s->level--;
            } else {
                JSAtom atom = s->runtime->classArray[p->class_id].class_name;
                jsPutc(s, '[');
                jsPrintAtom(s, atom);
                if (s->options.rawDump) {
                    jsPrintf(s, " %p", (void *)p);
                }
                jsPutc(s, ']');
            }
        }
        break;
    case JS_TAG_SYMBOL:
        {
            JSAtomStruct *p = (JSAtomStruct *)value.asPointer();
            jsPrintAtom(s, s->runtime->GetAtomIndex(p));
        }
        break;
    case JS_TAG_MODULE:
        jsPuts(s, CSTR("[module]"));
        break;
    default:
        jsPrintf(s, "[unknown tag %d]", tag);
        break;
    }
}

void JS_PrintValueSetDefaultOptions(JSPrintValueOptions *options)
{
    memset(options, 0, sizeof(*options));
    options->max_depth = 2;
    options->maximumStringLength = 1000;
    options->maximumItemCount = 100;
}

/* Note: the 'write_func' callback shall not modify the values which
   are being printed */
void JSRuntime::PrintValueInternal(JSContext *context, JSPrintValueWrite *writeFunction, void *writeOpaque, JSValueConst value, const JSPrintValueOptions *options)
{
    JSRuntime *runtime = this;
    JSPrintValueState ss, *s = &ss;
    if (options)
        s->options = *options;
    else
        JS_PrintValueSetDefaultOptions(&s->options);
    if (s->options.max_depth <= 0)
        s->options.max_depth = JS_PRINT_MAX_DEPTH;
    else
        s->options.max_depth = minimumInt(s->options.max_depth, JS_PRINT_MAX_DEPTH);
    if (s->options.maximumStringLength == 0)
        s->options.maximumStringLength = UINT32_MAX;
    if (s->options.maximumItemCount == 0)
        s->options.maximumItemCount = UINT32_MAX;
    s->runtime = runtime;
    s->context = context;
    s->writeFunction = writeFunction;
    s->writeOpaque = writeOpaque;
    s->level = 0;
    jsPrintValue(s, value);
}

void JSRuntime::PrintValue(JSPrintValueWrite *writeFunction, void *writeOpaque, JSValueConst value, const JSPrintValueOptions *options)
{
    JSRuntime *runtime = this;
    runtime->PrintValueInternal(NULL, writeFunction, writeOpaque, value, options);
}

void JSContext::PrintValue(JSPrintValueWrite *writeFunction, void *writeOpaque, JSValueConst value, const JSPrintValueOptions *options)
{
    JSContext *context = this;
    context->runtime->PrintValueInternal(context, writeFunction, writeOpaque, value, options);
}
