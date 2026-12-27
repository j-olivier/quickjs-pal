/*
 * QuickJS Javascript Engine
 *
 * JSON
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

/* JSON */

static int jsonParseExpect(JSParseState *s, int token)
{
    if (s->token.value != token) {
        /* XXX: dump token correctly in all cases */
        return jsParseError(s, "expecting '%c'", token);
    }
    return jsonNextToken(s);
}


typedef struct {
    int count;
    uint32_t hashSize;
    struct JSONParseRecordEntry *entries;
    uint32_t *hash_table;
} JSONParseRecordObject;
    
typedef struct JSONParseRecord {
    JSValue value;
    union {
        JSONParseRecordObject object;
        struct {
            int count;
            struct JSONParseRecord *elements;
        } array;
        struct {
            uint32_t sourcePosition;
            uint32_t sourceLength;
        } primitive;
    } u;
} JSONParseRecord;

typedef struct JSONParseRecordEntry {
    JSAtom atom;
    uint32_t hashNext;
    JSONParseRecord parseRecord;
} JSONParseRecordEntry;

static void jsonParseRecordInitializeObject(JSContext *context, JSONParseRecord *propertySlot, JSValueConst value)
{
    propertySlot->value = context->DupValue(value);
    propertySlot->u.object.count = 0;
    propertySlot->u.object.entries = NULL;
    propertySlot->u.object.hash_table = NULL;
    propertySlot->u.object.hashSize = 0;
}

static void jsonParseRecordInitializeArray(JSContext *context, JSONParseRecord *propertySlot, JSValueConst value)
{
    propertySlot->value = context->DupValue(value);
    propertySlot->u.array.count = 0;
    propertySlot->u.array.elements = NULL;
}

static void jsonParseRecordInitializePrimitive(JSContext *context, JSONParseRecord *propertySlot, JSValueConst value,
                                             uint32_t sourcePosition, uint32_t sourceLength)
{
    propertySlot->value = context->DupValue(value);
    propertySlot->u.primitive.sourcePosition = sourcePosition;
    propertySlot->u.primitive.sourceLength = sourceLength;
}

static int jsonParseRecordResizeHash(JSContext *context, JSONParseRecordObject *po, uint32_t newHashSize)
{
    uint32_t i, h, *newHashTable;
    JSONParseRecordEntry *e;

    newHashTable = (uint32_t *)context->MallocArray(newHashSize, sizeof(newHashTable[0]));
    if (!newHashTable)
        return -1;
    context->Free(po->hash_table);
    po->hash_table = newHashTable;
    po->hashSize = newHashSize;

    for(i = 0; i < po->hashSize; i++) {
        po->hash_table[i] = -1;
    }
    for(i = 0; i < po->count; i++) {
        e = &po->entries[i];
        h = e->atom & (po->hashSize - 1);
        e->hashNext = po->hash_table[h];
        po->hash_table[h] = i;
    }
    return 0;
}

static JSONParseRecord *jsonParseRecordAdd(JSContext *context, JSONParseRecord *propertySlot, JSAtom key, int *psize)
{
    JSONParseRecordObject *po = &propertySlot->u.object;
    JSONParseRecordEntry *e;
    JSONParseRecord *pr1;
    uint32_t h;
    
    if (jsExpandArray(context, &po->entries,
                        psize, po->count + 1)) {
        return NULL;
    }
    /* don't use a hash table when the number of entries is small */
    if (po->count >= 8 && (po->count + 1) > po->hashSize) {
        int hashBits = 32 - clz32(po->count);
        if (jsonParseRecordResizeHash(context, po, 1 << hashBits))
            return NULL;
    }

    e = &po->entries[po->count++];
    e->atom = context->DupAtom(key);
    pr1 = &e->parseRecord;
    pr1->value = JS_UNDEFINED;
    if (po->hashSize != 0) {
        h = key & (po->hashSize - 1);
        e->hashNext = po->hash_table[h];
        po->hash_table[h] = po->count - 1;
    }
    return pr1;
}

static JSONParseRecord *jsonParseRecordFind(JSONParseRecord *propertySlot, JSAtom key)
{
    JSONParseRecordObject *po = &propertySlot->u.object;
    JSONParseRecordEntry *e;
    uint32_t h, i;
    
    if (po->hashSize == 0) {
        for(i = 0; i < po->count; i++) {
            if (po->entries[i].atom == key)
                return &po->entries[i].parseRecord;
        }
    } else {
        h = key & (po->hashSize - 1);
        i = po->hash_table[h];
        while (i != -1) {
            e = &po->entries[i];
            if (e->atom == key)
                return &e->parseRecord;
            i = e->hashNext;
        }
    }
    return NULL;
}

static void jsonFreeParseRecord(JSContext *context, JSONParseRecord *propertySlot)
{
    int i;
    if (!propertySlot)
        return;
    if (JS_IsObject(propertySlot->value)) {
        if (context->IsArray(propertySlot->value)) {
            for(i = 0; i < propertySlot->u.array.count; i++) {
                jsonFreeParseRecord(context, &propertySlot->u.array.elements[i]);
            }
            context->Free(propertySlot->u.array.elements);
        } else {
            for(i = 0; i < propertySlot->u.object.count; i++) {
                context->FreeAtom(propertySlot->u.object.entries[i].atom);
                jsonFreeParseRecord(context, &propertySlot->u.object.entries[i].parseRecord);
            }
            context->Free(propertySlot->u.object.entries);
            context->Free(propertySlot->u.object.hash_table);
        }
    }
    context->FreeValue(propertySlot->value);
    propertySlot->value = JS_UNDEFINED; /* fail safe */
}

/* 'pr' can be NULL */
static JSValue jsonParseValue(JSParseState *s, JSONParseRecord *propertySlot)
{
    JSContext *context = s->context;
    JSValue value = JS_NULL;
    int returnValue;

    if (propertySlot) {
        propertySlot->value = JS_UNDEFINED;
    }
    
    switch(s->token.value) {
    case '{':
        {
            JSValue propertyValue;
            JSAtom prop_name;
            JSONParseRecord *pr1;
            int pr_size;
            
            if (jsonNextToken(s))
                goto fail;
            value = context->NewObject();
            if (JS_IsException(value))
                goto fail;
            if (propertySlot) {
                jsonParseRecordInitializeObject(context, propertySlot, value);
                pr_size = 0;
            }
            if (s->token.value != '}') {
                for(;;) {
                    if (s->token.value == TOK_STRING) {
                        prop_name = context->ValueToAtom(s->token.u.str.str);
                        if (prop_name == JS_ATOM_NULL)
                            goto fail;
                    } else if (s->extensionJson && s->token.value == TOK_IDENT) {
                        prop_name = context->DupAtom(s->token.u.identifier.atom);
                    } else {
                        jsParseError(s, "expecting property name");
                        goto fail;
                    }
                    if (jsonNextToken(s))
                        goto fail1;
                    if (jsonParseExpect(s, ':'))
                        goto fail1;
                    if (propertySlot) {
                        pr1 = jsonParseRecordAdd(context, propertySlot, prop_name, &pr_size);
                        if (!pr1)
                            goto fail1;
                    } else {
                        pr1 = NULL;
                    }
                    propertyValue = jsonParseValue(s, pr1);
                    if (JS_IsException(propertyValue)) {
                    fail1:
                        context->FreeAtom(prop_name);
                        goto fail;
                    }
                    returnValue = context->DefinePropertyValue(value, prop_name,
                                                 propertyValue, JS_PROP_C_W_E);
                    context->FreeAtom(prop_name);
                    if (returnValue < 0)
                        goto fail;

                    if (s->token.value != ',')
                        break;
                    if (jsonNextToken(s))
                        goto fail;
                    if (s->extensionJson && s->token.value == '}')
                        break;
                }
            }
            if (jsonParseExpect(s, '}'))
                goto fail;
        }
        break;
    case '[':
        {
            JSValue el;
            uint32_t index;
            JSONParseRecord *pr1;
            int pr_size;
            
            if (jsonNextToken(s))
                goto fail;
            value = context->NewArray();
            if (JS_IsException(value))
                goto fail;
            if (propertySlot) {
                jsonParseRecordInitializeArray(context, propertySlot, value);
                pr_size = 0;
            }
            if (s->token.value != ']') {
                index = 0;
                for(;;) {
                    if (propertySlot) {
                        if (jsExpandArray(context, &propertySlot->u.array.elements,
                                            &pr_size, propertySlot->u.array.count + 1))
                            goto fail;
                        pr1 = &propertySlot->u.array.elements[propertySlot->u.array.count++];
                        pr1->value = JS_UNDEFINED;
                    } else {
                        pr1 = NULL;
                    }
                    el = jsonParseValue(s, pr1);
                    if (JS_IsException(el))
                        goto fail;
                    returnValue = context->DefinePropertyValueUint32(value, index, el, JS_PROP_C_W_E);
                    if (returnValue < 0)
                        goto fail;
                    if (s->token.value != ',')
                        break;
                    if (jsonNextToken(s))
                        goto fail;
                    index++;
                    if (s->extensionJson && s->token.value == ']')
                        break;
                }
            }
            if (jsonParseExpect(s, ']'))
                goto fail;
        }
        break;
    case TOK_STRING:
        value = context->DupValue(s->token.u.str.str);
        if (propertySlot) {
            jsonParseRecordInitializePrimitive(context, propertySlot, value, 
                                             s->token.pointer - s->buf_start,
                                             s->buf_ptr - s->token.pointer);
        }
        if (jsonNextToken(s))
            goto fail;
        break;
    case TOK_NUMBER:
        value = s->token.u.number.value;
        if (propertySlot) {
            jsonParseRecordInitializePrimitive(context, propertySlot, value, 
                                             s->token.pointer - s->buf_start,
                                             s->buf_ptr - s->token.pointer);
        }
        if (jsonNextToken(s))
            goto fail;
        break;
    case TOK_IDENT:
        if (s->token.u.identifier.atom == JS_ATOM_false ||
            s->token.u.identifier.atom == JS_ATOM_true) {
            value = context->NewBool(s->token.u.identifier.atom == JS_ATOM_true);
            if (propertySlot) {
                jsonParseRecordInitializePrimitive(context, propertySlot, value, 
                                                 s->token.pointer - s->buf_start,
                                                 s->buf_ptr - s->token.pointer);
            }
        } else if (s->token.u.identifier.atom == JS_ATOM_null) {
            value = JS_NULL;
            if (propertySlot) {
                jsonParseRecordInitializePrimitive(context, propertySlot, value, 
                                                 s->token.pointer - s->buf_start,
                                                 s->buf_ptr - s->token.pointer);
            }
        } else if (s->token.u.identifier.atom == JS_ATOM_NaN && s->extensionJson) {
            /* Note: json5 identifier handling is ambiguous e.g. is 
               '{ NaN: 1 }' a valid JSON5 production ? */ 
            value = s->context->NewFloat64(NAN);
        } else if (s->token.u.identifier.atom == JS_ATOM_Infinity && s->extensionJson) {
            value = s->context->NewFloat64(INFINITY);
        } else {
            goto definitionToken;
        }
        if (jsonNextToken(s))
            goto fail;
        break;
    default:
    definitionToken:
        if (s->token.value == TOK_EOF) {
            jsParseError(s, "Unexpected end of JSON input");
        } else {
            jsParseError(s, "unexpected token: '%.*s'",
                           (int)(s->buf_ptr - s->token.pointer), s->token.pointer);
        }
        goto fail;
    }
    return value;
 fail:
    jsonFreeParseRecord(context, propertySlot);
    context->FreeValue(value);
    return JS_EXCEPTION;
}

JSValue JS_ParseJSON3(JSContext *context, const char *buffer, size_t bufferLength,
                      const char *filename, int flags, JSONParseRecord *propertySlot)
{
    JSParseState s1, *s = &s1;
    JSValue value = JS_UNDEFINED;

    jsParseInitialize(context, s, buffer, bufferLength, filename);
    s->extensionJson = ((flags & JS_PARSE_JSON_EXT) != 0);
    if (jsonNextToken(s))
        goto fail;
    value = jsonParseValue(s, propertySlot);
    if (JS_IsException(value))
        goto fail;
    if (s->token.value != TOK_EOF) {
        if (jsParseError(s, "unexpected data at the end")) {
            jsonFreeParseRecord(context, propertySlot);
            goto fail;
        }
    }
    return value;
 fail:
    context->FreeValue(value);
    freeToken(s, &s->token);
    return JS_EXCEPTION;
}

JSValue JSContext::ParseJSON2(const char *buffer, size_t bufferLength, const char *filename, int flags)
{
    JSContext *context = this;
    return JS_ParseJSON3(context, buffer, bufferLength, filename, flags, NULL);
}

JSValue JSContext::ParseJSON(const char *buffer, size_t bufferLength, const char *filename)
{
    JSContext *context = this;
    return JS_ParseJSON3(context, buffer, bufferLength, filename, 0, NULL);
}

/* if pr != NULL, then pr->value = holder by construction */
static JSValue internalizeJsonProperty(JSContext *context, JSValueConst holder,
                                         JSAtom name, JSValueConst reviver,
                                         const char *textString, JSONParseRecord *propertySlot)
{
    JSValue value, newElement, nameValue, result, reviverContext;
    JSValueConst arguments[3];
    int returnValue, is_array;
    uint32_t i, length = 0;
    JSAtom property;
    JSPropertyEnum *atoms = NULL;

    if (context->runtime->CheckStackOverflow(0)) {
        return context->ThrowStackOverflow();
    }

    value = context->GetProperty(holder, name);
    if (JS_IsException(value))
        return value;

    if (propertySlot) {
        if (context->IsArray(propertySlot->value)) {
            if (__JS_AtomIsTaggedInt(name)) {
                uint32_t index = __JS_AtomToUInt32(name);
                if (index < propertySlot->u.array.count) {
                    propertySlot = &propertySlot->u.array.elements[index];
                } else {
                    propertySlot = NULL;
                }
            }
        } else {
            propertySlot = jsonParseRecordFind(propertySlot, name);
        }
        if (propertySlot && !jsSameValue(context, propertySlot->value, value)) {
            propertySlot = NULL;
        }
    }

    reviverContext = context->NewObject();
    if (JS_IsException(reviverContext))
        goto fail;
    
    if (JS_IsObject(value)) {
        is_array = context->IsArray(value);
        if (is_array < 0)
            goto fail;
        if (is_array) {
            if (jsGetLength32(context, &length, value))
                goto fail;
        } else {
            returnValue = JS_GetOwnPropertyNamesInternal(context, &atoms, &length, JS_VALUE_GET_OBJ(value), JS_GPN_ENUM_ONLY | JS_GPN_STRING_MASK);
            if (returnValue < 0)
                goto fail;
        }
        for(i = 0; i < length; i++) {
            if (is_array) {
                property = context->NewAtomUInt32(i);
                if (property == JS_ATOM_NULL)
                    goto fail;
            } else {
                property = context->DupAtom(atoms[i].atom);
            }
            newElement = internalizeJsonProperty(context, value, property, reviver, textString, propertySlot);
            if (JS_IsException(newElement)) {
                context->FreeAtom(property);
                goto fail;
            }
            if (JS_IsUndefined(newElement)) {
                returnValue = context->DeleteProperty(value, property, 0);
            } else {
                returnValue = context->DefinePropertyValue(value, property, newElement, JS_PROP_C_W_E);
            }
            context->FreeAtom(property);
            if (returnValue < 0)
                goto fail;
        }
    } else {
        if (propertySlot) {
            newElement = context->NewStringLen(textString + propertySlot->u.primitive.sourcePosition,
                                     propertySlot->u.primitive.sourceLength);
            if (JS_IsException(newElement))
                goto fail;
            if (context->DefinePropertyValue(reviverContext, JS_ATOM_source, newElement, JS_PROP_C_W_E) < 0)
                goto fail;
        }
    }
    context->FreePropertyEnum(atoms, length);
    atoms = NULL;
    nameValue = context->AtomToValue(name);
    if (JS_IsException(nameValue))
        goto fail;
    arguments[0] = nameValue;
    arguments[1] = value;
    arguments[2] = reviverContext;
    result = context->Call(reviver, holder, 3, arguments);
    context->FreeValue(nameValue);
    context->FreeValue(value);
    context->FreeValue(reviverContext);
    return result;
 fail:
    context->FreePropertyEnum(atoms, length);
    context->FreeValue(reviverContext);
    context->FreeValue(value);
    return JS_EXCEPTION;
}

static JSValue jsJsonParse(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    JSValue object;
    const char *str;
    size_t length;
    
    str = context->ToCStringLen(&length, argumentValues[0]);
    if (!str)
        return JS_EXCEPTION;
    if (argumentCount > 1 && JS_IsFunction(context, argumentValues[1])) {
        JSONParseRecord propertySlotS, *propertySlot = &propertySlotS, *pr1;
        JSValue root;
        JSValueConst reviver;
        int size;
        
        reviver = argumentValues[1];
        root = context->NewObject();
        if (JS_IsException(root))
            goto fail;
        jsonParseRecordInitializeObject(context, propertySlot, root);
        size = 0;
        pr1 = jsonParseRecordAdd(context, propertySlot, JS_ATOM_empty_string, &size);
        if (!pr1)
            goto fail1;

        object = JS_ParseJSON3(context, str, length, "<input>", 0, pr1);
        if (JS_IsException(object))
            goto fail1;
        
        if (context->DefinePropertyValue(root, JS_ATOM_empty_string, object,
                                   JS_PROP_C_W_E) < 0) {
            context->FreeValue(object);
        fail1:
            jsonFreeParseRecord(context, propertySlot);
            context->FreeValue(root);
            goto fail;
        }
        
        object = internalizeJsonProperty(context, root, JS_ATOM_empty_string,
                                        reviver, str, propertySlot);
        jsonFreeParseRecord(context, propertySlot);
        context->FreeValue(root);
    } else {
        object = JS_ParseJSON3(context, str, length, "<input>", 0, NULL);
    }
    context->FreeCString(str);
    return object;
 fail:
    context->FreeCString(str);
    return JS_EXCEPTION;
}

static JSValue js_json_isRawJSON(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst object = argumentValues[0];
    if (object.tag() == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(object);
        return context->NewBool(p->class_id == JS_CLASS_RAWJSON);
    } else {
        return JS_FALSE;
    }
}

static BOOL isValidRawJsonChar(int c)
{
    return ((c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') ||
            c == '-' || 
            c == '"');
}

static JSValue js_json_rawJSON(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    JSValue str, result, object;
    JSString *p;
    str = context->ToString(argumentValues[0]);
    if (JS_IsException(str))
        return str;
    p = JS_VALUE_GET_STRING(str);
    if (p->length == 0 ||
        !isValidRawJsonChar(stringGet(p, 0)) ||
        !isValidRawJsonChar(stringGet(p, p->length - 1))) {
        goto syntaxError;
    }
    result = jsJsonParse(context, JS_UNDEFINED, 1, (JSValueConst *)&str);
    if (JS_IsException(result)) {
    syntaxError:
        context->ThrowSyntaxError("invalid rawJSON string");
        goto fail;
    }
    context->FreeValue(result);
    
    object = context->NewObjectProtoClass(JS_NULL, JS_CLASS_RAWJSON);
    if (JS_IsException(object))
        goto fail;
    if (context->DefinePropertyValue(object, JS_ATOM_rawJSON, str, JS_PROP_ENUMERABLE) < 0) {
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    context->PreventExtensions(object);
    return object;
 fail:
    context->FreeValue(str);
    return JS_EXCEPTION;
}


typedef struct JSONStringifyContext {
    JSValueConst replacerFunction;
    JSValue stack;
    JSValue propertyList;
    JSValue gap;
    JSValue empty;
    StringBuffer *b;
} JSONStringifyContext;

static int JS_ToQuotedString(JSContext *context, StringBuffer *b, JSValueConst val1)
{
    JSValue value;
    JSString *p;
    int i;
    uint32_t c;
    char buffer[16];

    value = JS_ToStringCheckObject(context, val1);
    if (JS_IsException(value))
        return -1;
    p = JS_VALUE_GET_STRING(value);

    if (stringBufferPutc8(b, '\"'))
        goto fail;
    for(i = 0; i < p->length; ) {
        c = stringGetc(p, &i);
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
        case '\"':
        case '\\':
        quote:
            if (stringBufferPutc8(b, '\\'))
                goto fail;
            if (stringBufferPutc8(b, c))
                goto fail;
            break;
        default:
            if (c < 32 || isSurrogate(c)) {
                int n = snprintf(buffer, sizeof(buffer), "\\u%04x", c);
                if (stringBufferPuts8(b, CString(buffer, n)))
                    goto fail;
            } else {
                if (stringBufferPutc(b, c))
                    goto fail;
            }
            break;
        }
    }
    if (stringBufferPutc8(b, '\"'))
        goto fail;
    context->FreeValue(value);
    return 0;
 fail:
    context->FreeValue(value);
    return -1;
}

static int JS_ToQuotedStringFree(JSContext *context, StringBuffer *b, JSValue value) {
    int returnValue = JS_ToQuotedString(context, b, value);
    context->FreeValue(value);
    return returnValue;
}

static JSValue jsJsonCheck(JSContext *context, JSONStringifyContext *jsc,
                             JSValueConst holder, JSValue value, JSValueConst key)
{
    JSValue v;
    JSValueConst arguments[2];

    /* check for object.toJSON method */
    /* ECMA specifies this is done only for Object and BigInt */
    if (JS_IsObject(value) || context->IsBigInt(value)) {
        JSValue f = context->GetProperty(value, JS_ATOM_toJSON);
        if (JS_IsException(f))
            goto exception;
        if (JS_IsFunction(context, f)) {
            v = JS_CallFree(context, f, value, 1, &key);
            context->FreeValue(value);
            value = v;
            if (JS_IsException(value))
                goto exception;
        } else {
            context->FreeValue(f);
        }
    }

    if (!JS_IsUndefined(jsc->replacerFunction)) {
        arguments[0] = key;
        arguments[1] = value;
        v = context->Call(jsc->replacerFunction, holder, 2, arguments);
        context->FreeValue(value);
        value = v;
        if (JS_IsException(value))
            goto exception;
    }

    switch (value.normTag()) {
    case JS_TAG_OBJECT:
        if (JS_IsFunction(context, value))
            break;
    case JS_TAG_STRING:
    case JS_TAG_STRING_ROPE:
    case JS_TAG_INT:
    case JS_TAG_FLOAT64:
    case JS_TAG_BOOL:
    case JS_TAG_NULL:
    case JS_TAG_SHORT_BIG_INT:
    case JS_TAG_BIG_INT:
    case JS_TAG_EXCEPTION:
        return value;
    default:
        break;
    }
    context->FreeValue(value);
    return JS_UNDEFINED;

exception:
    context->FreeValue(value);
    return JS_EXCEPTION;
}

static int jsJsonToString(JSContext *context, JSONStringifyContext *jsc,
                          JSValueConst holder, JSValue value,
                          JSValueConst indent)
{
    JSValue indent1, sep, sep1, tab, v, property;
    JSObject *p;
    int64_t i, length;
    int cl, returnValue;
    BOOL hasContent;

    indent1 = JS_UNDEFINED;
    sep = JS_UNDEFINED;
    sep1 = JS_UNDEFINED;
    tab = JS_UNDEFINED;
    property = JS_UNDEFINED;

    if (context->runtime->CheckStackOverflow(0)) {
        context->ThrowStackOverflow();
        goto exception;
    }

    if (JS_IsObject(value)) {
        p = JS_VALUE_GET_OBJ(value);
        cl = p->class_id;
        if (cl == JS_CLASS_STRING) {
            value = JS_ToStringFree(context, value);
            if (JS_IsException(value))
                goto exception;
            goto concatPrimitive;
        } else if (cl == JS_CLASS_NUMBER) {
            value = JS_ToNumberFree(context, value);
            if (JS_IsException(value))
                goto exception;
            goto concatPrimitive;
        } else if (cl == JS_CLASS_BOOLEAN || cl == JS_CLASS_BIG_INT) {
            /* This will thow the same error as for the primitive object */
            set_value(context, &value, context->DupValue(p->u.objectData));
            goto concatPrimitive;
        } else if (cl == JS_CLASS_RAWJSON) {
            JSValue val1;
            val1 = context->GetProperty(value, JS_ATOM_rawJSON);
            if (JS_IsException(val1))
                goto exception;
            context->FreeValue(value);
            value = val1;
            goto concatValue;
        }
        v = jsArrayIncludes(context, jsc->stack, 1, (JSValueConst *)&value);
        if (JS_IsException(v))
            goto exception;
        if (JS_ToBoolFree(context, v)) {
            context->ThrowTypeError("circular reference");
            goto exception;
        }
        indent1 = JS_ConcatString(context, context->DupValue(indent), context->DupValue(jsc->gap));
        if (JS_IsException(indent1))
            goto exception;
        if (!JS_IsEmptyString(jsc->gap)) {
            sep = JS_ConcatString3(context, CSTR("\n"), context->DupValue(indent1), CSTR(""));
            if (JS_IsException(sep))
                goto exception;
            sep1 = jsNewString8(context, CSTR(" "));
            if (JS_IsException(sep1))
                goto exception;
        } else {
            sep = context->DupValue(jsc->empty);
            sep1 = context->DupValue(jsc->empty);
        }
        v = jsArrayPush(context, jsc->stack, 1, (JSValueConst *)&value, 0);
        if (checkExceptionFree(context, v))
            goto exception;
        returnValue = context->IsArray(value);
        if (returnValue < 0)
            goto exception;
        if (returnValue) {
            if (jsGetLength64(context, &length, value))
                goto exception;
            stringBufferPutc8(jsc->b, '[');
            for(i = 0; i < length; i++) {
                if (i > 0)
                    stringBufferPutc8(jsc->b, ',');
                stringBufferConcatValue(jsc->b, sep);
                v = JS_GetPropertyInt64(context, value, i);
                if (JS_IsException(v))
                    goto exception;
                /* XXX: could do this string conversion only when needed */
                property = JS_ToStringFree(context, context->NewInt64(i));
                if (JS_IsException(property))
                    goto exception;
                v = jsJsonCheck(context, jsc, value, v, property);
                context->FreeValue(property);
                property = JS_UNDEFINED;
                if (JS_IsException(v))
                    goto exception;
                if (JS_IsUndefined(v))
                    v = JS_NULL;
                if (jsJsonToString(context, jsc, value, v, indent1))
                    goto exception;
            }
            if (length > 0 && !JS_IsEmptyString(jsc->gap)) {
                stringBufferPutc8(jsc->b, '\n');
                stringBufferConcatValue(jsc->b, indent);
            }
            stringBufferPutc8(jsc->b, ']');
        } else {
            if (!JS_IsUndefined(jsc->propertyList))
                tab = context->DupValue(jsc->propertyList);
            else
                tab = jsObjectKeys(context, JS_UNDEFINED, 1, (JSValueConst *)&value, JS_ITERATOR_KIND_KEY);
            if (JS_IsException(tab))
                goto exception;
            if (jsGetLength64(context, &length, tab))
                goto exception;
            stringBufferPutc8(jsc->b, '{');
            hasContent = FALSE;
            for(i = 0; i < length; i++) {
                context->FreeValue(property);
                property = JS_GetPropertyInt64(context, tab, i);
                if (JS_IsException(property))
                    goto exception;
                v = JS_GetPropertyValue(context, value, context->DupValue(property));
                if (JS_IsException(v))
                    goto exception;
                v = jsJsonCheck(context, jsc, value, v, property);
                if (JS_IsException(v))
                    goto exception;
                if (!JS_IsUndefined(v)) {
                    if (hasContent)
                        stringBufferPutc8(jsc->b, ',');
                    stringBufferConcatValue(jsc->b, sep);
                    if (JS_ToQuotedString(context, jsc->b, property)) {
                        context->FreeValue(v);
                        goto exception;
                    }
                    stringBufferPutc8(jsc->b, ':');
                    stringBufferConcatValue(jsc->b, sep1);
                    if (jsJsonToString(context, jsc, value, v, indent1))
                        goto exception;
                    hasContent = TRUE;
                }
            }
            if (hasContent && !JS_IsEmptyString(jsc->gap)) {
                stringBufferPutc8(jsc->b, '\n');
                stringBufferConcatValue(jsc->b, indent);
            }
            stringBufferPutc8(jsc->b, '}');
        }
        if (checkExceptionFree(context, jsArrayPop(context, jsc->stack, 0, NULL, 0)))
            goto exception;
        context->FreeValue(value);
        context->FreeValue(tab);
        context->FreeValue(sep);
        context->FreeValue(sep1);
        context->FreeValue(indent1);
        context->FreeValue(property);
        return 0;
    }
 concatPrimitive:
    switch (value.normTag()) {
    case JS_TAG_STRING:
    case JS_TAG_STRING_ROPE:
        return JS_ToQuotedStringFree(context, jsc->b, value);
    case JS_TAG_FLOAT64:
        if (!isfinite(value.asFloat64())) {
            value = JS_NULL;
        }
        goto concatValue;
    case JS_TAG_INT:
    case JS_TAG_BOOL:
    case JS_TAG_NULL:
    concatValue:
        return stringBufferConcatValueFree(jsc->b, value);
    case JS_TAG_SHORT_BIG_INT:
    case JS_TAG_BIG_INT:
        /* reject big numbers: use toJSON method to override */
        context->ThrowTypeError("Do not know how to serialize a BigInt");
        goto exception;
    default:
        context->FreeValue(value);
        return 0;
    }

exception:
    context->FreeValue(value);
    context->FreeValue(tab);
    context->FreeValue(sep);
    context->FreeValue(sep1);
    context->FreeValue(indent1);
    context->FreeValue(property);
    return -1;
}

JSValue JSContext::JSONStringify(JSValueConst object, JSValueConst replacer, JSValueConst space0)
{
    JSContext *context = this;
    StringBuffer bS;
    JSONStringifyContext jscS, *jsc = &jscS;
    JSValue value, v, space, returnValue, wrapper;
    int result;
    int64_t i, j, n;

    jsc->replacerFunction = JS_UNDEFINED;
    jsc->stack = JS_UNDEFINED;
    jsc->propertyList = JS_UNDEFINED;
    jsc->gap = JS_UNDEFINED;
    jsc->b = &bS;
    jsc->empty = context->AtomToString(JS_ATOM_empty_string);
    returnValue = JS_UNDEFINED;
    wrapper = JS_UNDEFINED;

    stringBufferInitialize(context, jsc->b, 0);
    jsc->stack = context->NewArray();
    if (JS_IsException(jsc->stack))
        goto exception;
    if (JS_IsFunction(context, replacer)) {
        jsc->replacerFunction = replacer;
    } else {
        result = context->IsArray(replacer);
        if (result < 0)
            goto exception;
        if (result) {
            /* XXX: enumeration is not fully correct */
            jsc->propertyList = context->NewArray();
            if (JS_IsException(jsc->propertyList))
                goto exception;
            if (jsGetLength64(context, &n, replacer))
                goto exception;
            for (i = j = 0; i < n; i++) {
                JSValue present;
                v = JS_GetPropertyInt64(context, replacer, i);
                if (JS_IsException(v))
                    goto exception;
                if (JS_IsObject(v)) {
                    JSObject *p = JS_VALUE_GET_OBJ(v);
                    if (p->class_id == JS_CLASS_STRING ||
                        p->class_id == JS_CLASS_NUMBER) {
                        v = JS_ToStringFree(context, v);
                        if (JS_IsException(v))
                            goto exception;
                    } else {
                        context->FreeValue(v);
                        continue;
                    }
                } else if (JS_IsNumber(v)) {
                    v = JS_ToStringFree(context, v);
                    if (JS_IsException(v))
                        goto exception;
                } else if (!JS_IsString(v)) {
                    context->FreeValue(v);
                    continue;
                }
                present = jsArrayIncludes(context, jsc->propertyList,
                                            1, (JSValueConst *)&v);
                if (JS_IsException(present)) {
                    context->FreeValue(v);
                    goto exception;
                }
                if (!JS_ToBoolFree(context, present)) {
                    context->SetPropertyInt64(jsc->propertyList, j++, v);
                } else {
                    context->FreeValue(v);
                }
            }
        }
    }
    space = context->DupValue(space0);
    if (JS_IsObject(space)) {
        JSObject *p = JS_VALUE_GET_OBJ(space);
        if (p->class_id == JS_CLASS_NUMBER) {
            space = JS_ToNumberFree(context, space);
        } else if (p->class_id == JS_CLASS_STRING) {
            space = JS_ToStringFree(context, space);
        }
        if (JS_IsException(space)) {
            context->FreeValue(space);
            goto exception;
        }
    }
    if (JS_IsNumber(space)) {
        int n;
        if (JS_ToInt32Clamp(context, &n, space, 0, 10, 0))
            goto exception;
        jsc->gap = jsNewString8Length(context, "          ", n);
    } else if (JS_IsString(space)) {
        JSString *p = JS_VALUE_GET_STRING(space);
        jsc->gap = jsSubtractString(context, p, 0, minimumInt(p->length, 10));
    } else {
        jsc->gap = context->DupValue(jsc->empty);
    }
    context->FreeValue(space);
    if (JS_IsException(jsc->gap))
        goto exception;
    wrapper = context->NewObject();
    if (JS_IsException(wrapper))
        goto exception;
    if (JS_DefinePropertyValueC(context, wrapper, JS_ATOM_empty_string,
                                object, JS_PROP_C_W_E) < 0)
        goto exception;
    value = context->DupValue(object);

    value = jsJsonCheck(context, jsc, wrapper, value, jsc->empty);
    if (JS_IsException(value))
        goto exception;
    if (JS_IsUndefined(value)) {
        returnValue = JS_UNDEFINED;
        goto done1;
    }
    if (jsJsonToString(context, jsc, wrapper, value, jsc->empty))
        goto exception;

    returnValue = stringBufferEnd(jsc->b);
    goto done;

exception:
    returnValue = JS_EXCEPTION;
done1:
    stringBufferFree(jsc->b);
done:
    context->FreeValue(wrapper);
    context->FreeValue(jsc->empty);
    context->FreeValue(jsc->gap);
    context->FreeValue(jsc->propertyList);
    context->FreeValue(jsc->stack);
    return returnValue;
}

static JSValue jsJsonStringify(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    // stringify(val, replacer, space)
    return context->JSONStringify(argumentValues[0], argumentValues[1], argumentValues[2]);
}

static const JSCFunctionListEntry jsJsonFunctions[] = {
    JS_CFUNC_DEF("isRawJSON", 1, js_json_isRawJSON ),
    JS_CFUNC_DEF("parse", 2, jsJsonParse ),
    JS_CFUNC_DEF("rawJSON", 1, js_json_rawJSON ),
    JS_CFUNC_DEF("stringify", 3, jsJsonStringify ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "JSON", JS_PROP_CONFIGURABLE ),
};

static const JSCFunctionListEntry jsJsonObject[] = {
    JS_OBJECT_DEF("JSON", jsJsonFunctions, countof(jsJsonFunctions), JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE ),
};

int JSContext::AddIntrinsicJSON()
{
    JSContext *context = this;
    /* add JSON as autoinit object */
    return context->SetPropertyFunctionList(context->globalObject, jsJsonObject, countof(jsJsonObject));
}
