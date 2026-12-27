/*
 * QuickJS Javascript Engine
 *
 * declarations of the functions and tables shared between the
 * separately compiled files
 *
 * Internal header of the engine implementation: include "src/internal.h"
 * instead of this file (see quickjs.c for the license).
 */

#ifndef QUICKJS_SHARED_H
#define QUICKJS_SHARED_H

#ifdef __cplusplus
extern "C" {
#endif

/* core/malloc.c */
extern const uint16_t jsMallocBlockSizes[JS_MALLOC_BLOCK_SIZE_COUNT];

/* core/runtime.c */
noInline int __js_expand_array_realloc(JSContext *context, void **parray,
                                               int elementSize, int *psize, int reqSize, int min_size);
noInline int __js_expand_array_static_realloc(JSContext *context, void **parray,
                                                      int elementSize, int *psize, int reqSize,
                                                      void *staticArray);
int initializeClassRange(JSRuntime *runtime, JSClassShortDef const *tab,
                            int start, int count);
int JS_EnqueueJob2(JSContext *context, JSJobFunc *jobFunction,
                          int argumentCount, JSValueConst *argumentValues, BOOL noException);
JSString *jsAllocateString(JSContext *context, int max_len, int isWideChar);

/* core/atom.c */
uint32_t hashString(const JSString *str, uint32_t h);
uint32_t hashStringRope(JSValueConst value, uint32_t h);
JSValue JS_NewSymbolInternal(JSContext *context, JSString *p, int atomType);
const char *JS_AtomGetStr(JSContext *context, char *buffer, int buf_size, JSAtom atom);

/* core/class.c */
void jsPalMutexLazyInitialize(JSPal *pal, pthread_mutex_t *mutex, uint32_t *state);

/* core/string.c */
JSValue jsNewString8Length(JSContext *context, const char *buffer, int length);
JSValue jsNewString8(JSContext *context, CString str);
JSValue jsNewString16Length(JSContext *context, const uint16_t *buffer, int length);
JSValue jsNewStringChar(JSContext *context, uint16_t c);
JSValue jsSubtractString(JSContext *context, JSString *p, int start, int end);
int stringBufferInit2(JSContext *context, StringBuffer *s, int size,
                               int isWide);
void stringBufferFree(StringBuffer *s);
int stringBufferPutc8(StringBuffer *s, uint32_t c);
int stringBufferPutc16(StringBuffer *s, uint32_t c);
int stringBufferPutcSlow(StringBuffer *s, uint32_t c);
int stringGetc(const JSString *p, int *pidx);
int stringBufferWrite8(StringBuffer *s, const uint8_t *p, int length);
int stringBufferPuts8(StringBuffer *s, CString str);
int stringBufferConcat(StringBuffer *s, const JSString *p,
                                uint32_t from, uint32_t to);
int stringBufferConcatValue(StringBuffer *s, JSValueConst v);
int stringBufferConcatValueFree(StringBuffer *s, JSValue v);
int stringBufferFill(StringBuffer *s, int c, int count);
JSValue stringBufferEnd(StringBuffer *s);
JSValue JS_ConcatString3(JSContext *context, CString str1,
                                JSValue str2, CString str3);
int jsStringCompare(JSContext *context,
                             const JSString *p1, const JSString *p2);
JSValue JS_ConcatString(JSContext *context, JSValue op1, JSValue op2);

/* core/shape.c */
uint32_t shapeHash(uint32_t h, uint32_t value);
noInline JSShape *jsNewShape2(JSContext *context, JSObject *prototype,
                                        int hashSize, int propertySize);
JSShape *jsDuplicateShape(JSShape *shape);
int addShapeProperty(JSContext *context, JSShape **psh,
                              JSObject *p, JSAtom atom, int propertyFlags);
JSValue JS_NewObjectFromShape(JSContext *context, JSShape *shape, JSClassID class_id,
                                     JSProperty *props);
JSObject *getPrototypeObject(JSValueConst prototypeValue);
JSValue JS_NewObjectProtoClassAlloc(JSContext *context, JSValueConst prototypeValue,
                                           JSClassID class_id, int nAllocateProperties);
int JS_SetObjectData(JSContext *context, JSValueConst object, JSValue value);
void jsFunctionSetProperties(JSContext *context, JSValueConst functionObject,
                                       JSAtom name, int length);
BOOL jsClassHasBytecode(JSClassID class_id);
JSValue JS_NewCFunction3(JSContext *context, JSCFunction *func,
                                CString name,
                                int length, JSCFunctionEnum cproto, int magic,
                                JSValueConst prototypeValue, int nFields);
void jsBytecodeFunctionFinalizer(JSRuntime *runtime, JSValue value);
void jsBytecodeFunctionMark(JSRuntime *runtime, JSValueConst value,
                                      JS_MarkFunc *markFunction);

/* core/exception.c */
void buildBacktrace(JSContext *context, JSValueConst errorValue,
                            const char *filename, int line_num, int colNumber,
                            int backtraceFlags);
noInline __exception int __js_poll_interrupts(JSContext *context);

/* core/property.c */
void JS_SetImmutablePrototype(JSContext *context, JSValueConst object);
int JS_SetPrototypeInternal(JSContext *context, JSValueConst object,
                                   JSValueConst prototypeValue,
                                   BOOL throwFlag);
JSValue JS_GetPrototypeFree(JSContext *context, JSValue object);
uint32_t jsStringObjectGetLength(JSContext *context,
                                         JSValueConst object);
int __exception JS_GetOwnPropertyNamesInternal(JSContext *context,
                                                      JSPropertyEnum **ptab,
                                                      uint32_t *plen,
                                                      JSObject *p, int flags);
int JS_GetOwnPropertyInternal(JSContext *context, JSPropertyDescriptor *descriptor,
                                     JSObject *p, JSAtom property);
JSValue JS_GetPropertyValue(JSContext *context, JSValueConst this_obj,
                                   JSValue property);
int JS_TryGetProperty(JSContext *context, JSValueConst object, JSAtom property, JSValue *pval);
int JS_TryGetPropertyInt64(JSContext *context, JSValueConst object, int64_t index, JSValue *pval);
JSValue JS_GetPropertyInt64(JSContext *context, JSValueConst object, int64_t index);
int deleteProperty(JSContext *context, JSObject *p, JSAtom atom);
int expandFastArray(JSContext *context, JSObject *p, uint32_t new_len);
JSValue jsAllocateFastArray(JSContext *context, int64_t length);
JSValue jsCreateArray(JSContext *context, int length, JSValueConst *tab);
JSValue jsCreateArrayFree(JSContext *context, int length, JSValue *tab);
void jsFreeDescriptor(JSContext *context, JSPropertyDescriptor *descriptor);
int JS_SetPropertyValue(JSContext *context, JSValueConst this_obj,
                               JSValue property, JSValue value, int flags);
BOOL checkDefinePropertyFlags(int propertyFlags, int flags);
int JS_DefinePropertyValueC(JSContext *context, JSValueConst this_obj,
                            JSAtom property, JSValueConst  value, int flags);
int JS_DefinePropertyValueValue(JSContext *context, JSValueConst this_obj,
                                JSValue property, JSValue value, int flags);
int JS_DefinePropertyValueInt64(JSContext *context, JSValueConst this_obj,
                                int64_t index, JSValue value, int flags);
int JS_CreateDataPropertyUint32(JSContext *context, JSValueConst this_obj,
                                       int64_t index, JSValue value, int flags);
int JS_DeletePropertyInt64(JSContext *context, JSValueConst object, int64_t index, int flags);
BOOL JS_IsCFunction(JSContext *context, JSValueConst value, JSCFunction *func, int magic);
JSValue JS_ToPrimitiveFree(JSContext *context, JSValue value, int hint);
int JS_ToBoolFree(JSContext *context, JSValue value);
int skipSpaces(const char *programCounter);

/* core/bigint.c */
JSBigInt *jsBigintNew(JSContext *context, int length);
JSBigInt *jsBigintSetShort(JSBigIntBuf *buffer, JSValueConst value);
JSBigInt *jsBigintNormalize(JSContext *context, JSBigInt *a);
JSBigInt *jsBigintExtend(JSContext *context, JSBigInt *r,
                                  jsLimbT op1);
double jsBigintToFloat64(JSContext *context, const JSBigInt *a);
JSBigInt *jsBigintFromFloat64(JSContext *context, int *pres, double a1);
JSValue jsBigintToString1(JSContext *context, JSValueConst value, int radix);
JSValue JS_CompactBigInt(JSContext *context, JSBigInt *p);

/* core/convert.c */
JSValue jsAtof(JSContext *context, const char *str, const char **pp,
                       int radix, int flags);
JSValue JS_ToNumeric(JSContext *context, JSValueConst value);
__exception int __JS_ToFloat64Free(JSContext *context, double *pres,
                                          JSValue value);
JSValue JS_ToNumber(JSContext *context, JSValueConst value);
__maybe_unused JSValue JS_ToIntegerFree(JSContext *context, JSValue value);
int JS_ToInt32Clamp(JSContext *context, int *pres, JSValueConst value,
                           int minimum, int maximum, int minimumOffset);
int JS_ToInt64Sat(JSContext *context, int64_t *pres, JSValueConst value);
int JS_ToInt64SatF(JSContext *context, int64_t *pres, JSValueConst value);
int JS_ToInt64Clamp(JSContext *context, int64_t *pres, JSValueConst value,
                    int64_t minimum, int64_t maximum, int64_t negativeOffset);
int JS_ToInt32Free(JSContext *context, int32_t *pres, JSValue value);
int JS_ToUint8ClampFree(JSContext *context, int32_t *pres, JSValue value);
__exception int JS_ToArrayLengthFree(JSContext *context, uint32_t *plen,
                                            JSValue value, BOOL isArrayConstructor);
BOOL isSafeInteger(double d);
__exception int JS_ToLengthFree(JSContext *context, int64_t *plen,
                                       JSValue value);
int JS_NumberIsInteger(JSContext *context, JSValueConst value);
JSValue jsDtoa2(JSContext *context,
                        double d, int radix, int nDigits, int flags);
JSValue JS_ToStringFree(JSContext *context, JSValue value);
JSValue JS_ToLocaleStringFree(JSContext *context, JSValue value,
                                     int argumentCount, JSValueConst *argumentValues);
JSValue JS_ToStringCheckObject(JSContext *context, JSValueConst value);

/* core/print.c */
void jsPrintAtom(JSPrintValueState *s, JSAtom atom);
uint32_t mapGetSize(JSMapState *s);

/* debug/dump.c */
void jsDumpValueWrite(void *opaque, const char *buffer, size_t length);
__maybe_unused void printAtom(JSContext *context, JSAtom atom);
__maybe_unused void JS_DumpValue(JSContext *context, const char *str, JSValueConst value);

/* core/operator.c */
double js_pow(double a, double b);
JSValue JS_StringToBigIntErr(JSContext *context, JSValue value);
JSValue JS_ToBigIntFree(JSContext *context, JSValue value);
JSValue JS_ToBigInt(JSContext *context, JSValueConst value);
BOOL jsStrictEq2(JSContext *context, JSValueConst op1, JSValueConst op2,
                          JSStrictEqModeEnum eqMode);
BOOL jsSameValue(JSContext *context, JSValueConst op1, JSValueConst op2);
BOOL jsSameValueZero(JSContext *context, JSValueConst op1, JSValueConst op2);

/* vm/vm_helpers.c */
JSValue jsThrowTypeError(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues);
JSValue js_function_proto_fileName(JSContext *context,
                                          JSValueConst thisValue);
JSValue js_function_proto_lineNumber(JSContext *context,
                                            JSValueConst thisValue, int isCol);
JSValue JS_GetIterator2(JSContext *context, JSValueConst object,
                               JSValueConst method);
JSValue JS_IteratorNext3(JSContext *context, JSValueConst enum_obj,
                                JSValueConst method,
                                int argumentCount, JSValueConst *argumentValues, int *pdone,
                                BOOL checkObject);
JSValue JS_IteratorNext2(JSContext *context, JSValueConst enum_obj,
                                JSValueConst method,
                                int argumentCount, JSValueConst *argumentValues, int *pdone);
JSValue JS_IteratorGetCompleteValue(JSContext *context, JSValueConst object,
                                           BOOL *pdone);
JSValue jsCreateIteratorResult(JSContext *context,
                                         JSValue value,
                                         BOOL done);
BOOL jsGetFastArray(JSContext *context, JSValueConst object,
                              JSValue **arrpp, uint32_t *countp);
__exception int JS_CopyDataProperties(JSContext *context,
                                             JSValueConst target,
                                             JSValueConst source0,
                                             JSValueConst excluded,
                                             BOOL setprop);
JSValueConst JS_GetActiveFunction(JSContext *context);
extern const uint16_t functionKindToClassId[4];

/* vm/interpreter.c */
JSValue JS_CallFree(JSContext *context, JSValue functionObject, JSValueConst this_obj,
                           int argumentCount, JSValueConst *argumentValues);
JSContext *JS_GetFunctionRealm(JSContext *context, JSValueConst functionObject);
JSValue JS_InvokeFree(JSContext *context, JSValue thisValue, JSAtom atom,
                             int argumentCount, JSValueConst *argumentValues);

/* vm/generator.c */
JSValue jsGeneratorNext(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues,
                                 BOOL *pdone, int magic);
void jsAsyncFunctionResolveFinalizer(JSRuntime *runtime, JSValue value);
void jsAsyncFunctionResolveMark(JSRuntime *runtime, JSValueConst value,
                                           JS_MarkFunc *markFunction);
JSValue jsAsyncFunctionResolveCall(JSContext *context,
                                              JSValueConst functionObject,
                                              JSValueConst this_obj,
                                              int argumentCount, JSValueConst *argumentValues,
                                              int flags);
JSValue jsAsyncFunctionCall(JSContext *context, JSValueConst functionObject,
                                      JSValueConst this_obj,
                                      int argumentCount, JSValueConst *argumentValues, int flags);
void jsAsyncGeneratorFinalizer(JSRuntime *runtime, JSValue object);
void jsAsyncGeneratorMark(JSRuntime *runtime, JSValueConst value,
                                    JS_MarkFunc *markFunction);
JSValue jsAsyncGeneratorNext(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues,
                                       int magic);
JSValue jsAsyncGeneratorFunctionCall(JSContext *context, JSValueConst functionObject,
                                                JSValueConst this_obj,
                                                int argumentCount, JSValueConst *argumentValues,
                                                int flags);

/* compiler/compile.c */
JSValue __JS_EvalInternal(JSContext *context, JSValueConst this_obj,
                                 const char *input, size_t inputLength,
                                 const char *filename, int flags, int scopeIndex);
JSValue JS_EvalObject(JSContext *context, JSValueConst this_obj,
                             JSValueConst value, int flags, int scopeIndex);

/* core/cfunction.c */
int checkFunction(JSContext *context, JSValueConst object);
int checkExceptionFree(JSContext *context, JSValue object);
JSValue JS_NewObjectProtoList(JSContext *context, JSValueConst prototype,
                                     const JSCFunctionListEntry *fields, int nFields);
int JS_SetConstructor2(JSContext *context,
                              JSValueConst functionObject,
                              JSValueConst prototype,
                              int prototypeFlags, int constructorFlags);
JSValue jsGlobalEval(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues);
JSValue js_global_isNaN(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues);
JSValue js_global_isFinite(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues);

/* builtins/object.c */
JSValue JS_ToObjectFree(JSContext *context, JSValue value);
int jsObjectToDescriptor(JSContext *context, JSPropertyDescriptor *d,
                          JSValueConst descriptor);
JSValue jsObjectConstructor(JSContext *context, JSValueConst new_target,
                                     int argumentCount, JSValueConst *argumentValues);
JSValue js_object_getPrototypeOf(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues, int magic);
JSValue js_object_defineProperty(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues, int magic);
JSValue js_object_getOwnPropertyDescriptor(JSContext *context, JSValueConst thisValue,
                                                  int argumentCount, JSValueConst *argumentValues, int magic);
JSValue JS_GetOwnPropertyNames2(JSContext *context, JSValueConst obj1,
                                       int flags, int kind);
JSValue jsObjectKeys(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues, int kind);
JSValue js_object_isExtensible(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues, int reflect);
JSValue js_object_preventExtensions(JSContext *context, JSValueConst thisValue,
                                           int argumentCount, JSValueConst *argumentValues, int reflect);
JSValue js_object_toString(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues);
JSValue jsObjectSeal(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues, int freezeFlag);
JSValue JS_SpeciesConstructor(JSContext *context, JSValueConst object,
                                     JSValueConst defaultConstructor);
extern const JSCFunctionListEntry jsObjectFunctions[23];
extern const JSCFunctionListEntry jsObjectPrototypeFunctions[11];

/* builtins/function.c */
JSValue jsFunctionPrototype(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues);
JSValue jsFunctionConstructor(JSContext *context, JSValueConst new_target,
                                       int argumentCount, JSValueConst *argumentValues, int magic);
__exception int jsGetLength32(JSContext *context, uint32_t *pres,
                                       JSValueConst object);
__exception int jsGetLength64(JSContext *context, int64_t *pres,
                                       JSValueConst object);
void freeArgumentList(JSContext *context, JSValue *tab, uint32_t length);
JSValue *buildArgumentList(JSContext *context, uint32_t *plen,
                               JSValueConst arrayArgument);
JSValue jsFunctionApply(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues, int magic);
extern const JSCFunctionListEntry jsFunctionPrototypeFunctions[8];

/* builtins/error.c */
JSValue jsErrorConstructor(JSContext *context, JSValueConst new_target,
                                    int argumentCount, JSValueConst *argumentValues, int magic);
extern const JSCFunctionListEntry jsErrorPrototypeFunctions[4];
extern const JSCFunctionListEntry jsNativeErrorPrototypeFunctions[18];
extern const JSCFunctionListEntry jsErrorFunctions[1];
JSValue jsAggregateErrorConstructor(JSContext *context,
                                              JSValueConst errors);

/* builtins/array.c */
JSValue jsArrayConstructor(JSContext *context, JSValueConst new_target,
                                    int argumentCount, JSValueConst *argumentValues);
void jsArrayFromAsyncFinalizer(JSRuntime *runtime, JSValue value);
void jsArrayFromAsyncMark(JSRuntime *runtime, JSValueConst value,
                                     JS_MarkFunc *markFunction);
JSValue jsGetThis(JSContext *context,
                           JSValueConst thisValue);
extern const JSCFunctionListEntry jsArrayFunctions[5];
JSValue jsArrayAt(JSContext *context, JSValueConst thisValue,
                           int argumentCount, JSValueConst *argumentValues);
JSValue jsArrayWith(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues);
JSValue jsArrayConcat(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues);
JSValue jsArrayEvery(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues, int special);
JSValue jsArrayReduce(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues, int special);
JSValue jsArrayFill(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues);
JSValue jsArrayIncludes(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues);
JSValue js_array_indexOf(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues);
JSValue js_array_lastIndexOf(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues);
JSValue jsArrayFind(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues, int mode);
JSValue js_array_toString(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues);
JSValue jsArrayJoin(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues, int toLocaleString);
JSValue jsArrayPop(JSContext *context, JSValueConst thisValue,
                            int argumentCount, JSValueConst *argumentValues, int shift);
JSValue jsArrayPush(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues, int unshift);
JSValue jsArrayReverse(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues);
JSValue js_array_toReversed(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues);
JSValue jsArraySlice(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues);
JSValue jsArraySplice(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues);
JSValue js_array_toSpliced(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues);
JSValue js_array_copyWithin(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues);
JSValue jsArrayFlatten(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues, int map);
JSValue jsArraySort(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues);
JSValue js_array_toSorted(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues);
void jsArrayIteratorFinalizer(JSRuntime *runtime, JSValue value);
void jsArrayIteratorMark(JSRuntime *runtime, JSValueConst value,
                                   JS_MarkFunc *markFunction);
JSValue jsCreateArrayIterator(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues, int magic);
JSValue jsArrayIteratorNext(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues,
                                      BOOL *pdone, int magic);

/* builtins/iterator.c */
void jsIteratorWrapFinalizer(JSRuntime *runtime, JSValue value);
void jsIteratorWrapMark(JSRuntime *runtime, JSValueConst value,
                                  JS_MarkFunc *markFunction);
extern const JSCFunctionListEntry jsIteratorWrapPrototypeFunctions[2];
JSValue jsIteratorConstructorGetset(JSContext *context,
                                              JSValueConst thisValue,
                                              int argumentCount, JSValueConst *argumentValues,
                                              int magic,
                                              JSValue *functionData);
JSValue jsIteratorConstructor(JSContext *context, JSValueConst new_target,
                                       int argumentCount, JSValueConst *argumentValues);
void jsIteratorConcatFinalizer(JSRuntime *runtime, JSValue value);
void jsIteratorConcatMark(JSRuntime *runtime, JSValueConst value,
                                    JS_MarkFunc *markFunction);
void jsIteratorZipFinalizer(JSRuntime *runtime, JSValue value);
void jsIteratorZipMark(JSRuntime *runtime, JSValueConst value,
                                 JS_MarkFunc *markFunction);
JSValue jsIteratorPrototypeIterator(JSContext *context, JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues);
JSValue jsAsyncIteratorPrototypeDispose(JSContext *context,
                                               JSValueConst thisValue,
                                               int argumentCount, JSValueConst *argumentValues);
void jsIteratorHelperFinalizer(JSRuntime *runtime, JSValue value);
void jsIteratorHelperMark(JSRuntime *runtime, JSValueConst value,
                                   JS_MarkFunc *markFunction);
extern const JSCFunctionListEntry jsIteratorFunctions[4];
extern const JSCFunctionListEntry jsIteratorPrototypeFunctions[18];
extern const JSCFunctionListEntry jsIteratorHelperPrototypeFunctions[3];
extern const JSCFunctionListEntry jsArrayPrototypeFunctions[40];
extern const JSCFunctionListEntry jsArrayIteratorPrototypeFunctions[2];

/* builtins/number.c */
JSValue jsNumberConstructor(JSContext *context, JSValueConst new_target,
                                     int argumentCount, JSValueConst *argumentValues);
extern const JSCFunctionListEntry jsNumberFunctions[14];
int jsGetRadix(JSContext *context, JSValueConst value);
extern const JSCFunctionListEntry jsNumberPrototypeFunctions[6];
JSValue js_parseInt(JSContext *context, JSValueConst thisValue,
                           int argumentCount, JSValueConst *argumentValues);
JSValue js_parseFloat(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues);
JSValue jsBooleanConstructor(JSContext *context, JSValueConst new_target,
                                     int argumentCount, JSValueConst *argumentValues);
extern const JSCFunctionListEntry jsBooleanPrototypeFunctions[2];

/* builtins/string.c */
extern const JSClassExoticMethods jsStringExoticMethods;
JSValue jsStringConstructor(JSContext *context, JSValueConst new_target,
                                     int argumentCount, JSValueConst *argumentValues);
int stringIndexofChar(JSString *p, int c, int from);
int64_t stringAdvanceIndex(JSString *p, int64_t index, BOOL unicode);
int jsStringFindInvalidCodepoint(JSString *p);
int js_string_GetSubstitution(JSContext *context,
                                     StringBuffer *b,
                                     JSValueConst matched,
                                     JSString *stackPointer,
                                     uint32_t position,
                                     JSValueConst capturesValue,
                                     JSValueConst namedCaptures,
                                     JSValueConst rep,
                                     uint8_t **captures,
                                     uint32_t capturesLength);
extern const JSCFunctionListEntry jsStringFunctions[3];
extern const JSCFunctionListEntry jsStringPrototypeFunctions[50];
extern const JSCFunctionListEntry jsStringIteratorPrototypeFunctions[2];

/* builtins/math.c */
void jsRandomInitialize(JSContext *context);
extern const JSCFunctionListEntry jsMathObject[1];
int getTimezoneOffset(int64_t time, JSPal *pal);
JSValue jsDateCreate(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues);

/* builtins/regexp.c */
void jsRegexpFinalizer(JSRuntime *runtime, JSValue value);
JSValue JS_NewRegexp(JSContext *context, JSValue pattern, JSValue byteCode);
int jsIsRegexp(JSContext *context, JSValueConst object);
void jsRegexpStringIteratorFinalizer(JSRuntime *runtime, JSValue value);
void jsRegexpStringIteratorMark(JSRuntime *runtime, JSValueConst value,
                                           JS_MarkFunc *markFunction);

/* builtins/proxy.c */
extern const JSCFunctionListEntry jsReflectObject[1];
int jsResolveProxy(JSContext *context, JSValueConst *pval, BOOL throwException);
JSValue jsSymbolConstructor(JSContext *context, JSValueConst new_target,
                                     int argumentCount, JSValueConst *argumentValues);
extern const JSCFunctionListEntry jsSymbolPrototypeFunctions[5];
extern const JSCFunctionListEntry jsSymbolFunctions[17];

/* builtins/collection.c */
BOOL jsWeakrefIsTarget(JSValueConst value);
BOOL jsWeakrefIsLive(JSValueConst value);
JSValue jsWeakrefNew(JSContext *context, JSValueConst value);
void mapDeleteWeakrefs(JSRuntime *runtime, JSWeakRefHeader *wh);
JSValue js_object_groupBy(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues, int isMap);
void jsMapFinalizer(JSRuntime *runtime, JSValue value);
void jsMapMark(JSRuntime *runtime, JSValueConst value, JS_MarkFunc *markFunction);
void jsMapIteratorFinalizer(JSRuntime *runtime, JSValue value);
void jsMapIteratorMark(JSRuntime *runtime, JSValueConst value,
                                 JS_MarkFunc *markFunction);
extern const JSCFunctionListEntry jsGeneratorFunctionPrototypeFunctions[1];
extern const JSCFunctionListEntry jsGeneratorPrototypeFunctions[4];

/* builtins/disposable.c */
JSValue jsNewSuppressedError(JSContext *context, JSValueConst error,
                                       JSValueConst suppressed);
JSValue jsSyncDisposeWrapper(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues,
                                       int magic, JSValue *functionData);
JSValue jsDisposableStackConstructor(JSContext *context,
                                               JSValueConst new_target,
                                               int argumentCount, JSValueConst *argumentValues,
                                               int class_id);
void jsDisposableStackFinalizer(JSRuntime *runtime, JSValue value);
void jsDisposableStackMark(JSRuntime *runtime, JSValueConst value,
                                     JS_MarkFunc *markFunction);
JSValue jsAsyncDisposeToUndef(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues,
                                         int magic, JSValue *functionData);
extern const JSCFunctionListEntry jsDisposableStackPrototypeFunctions[8];
extern const JSCFunctionListEntry jsAsyncDisposableStackPrototypeFunctions[8];

/* builtins/promise.c */
JSValue jsPromiseResolve(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues, int magic);
__exception int performPromiseThen(JSContext *context,
                                            JSValueConst promise,
                                            JSValueConst *resolveReject,
                                            JSValueConst *capResolvingFunctions);
JSValue jsPromiseThen(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues);
JSValue JS_CreateAsyncFromSyncIterator(JSContext *context,
                                              JSValueConst syncIterator);

/* builtins/global.c */
extern const JSCFunctionListEntry jsGlobalFunctions[15];

/* builtins/date.c */
JSValue getDateString(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues, int magic);

/* builtins/bigint.c */
int JS_AddIntrinsicBasicObjects(JSContext *context);

/* builtins/arraybuffer.c */
extern const uint8_t typedArraySizeLog2[JS_TYPED_ARRAY_COUNT];
JSValue jsArrayBufferConstructor3(JSContext *context,
                                            JSValueConst new_target,
                                            uint64_t length, uint64_t *max_len,
                                            JSClassID class_id,
                                            uint8_t *buffer,
                                            JSFreeArrayBufferDataFunc *free_func,
                                            void *opaque, BOOL allocateFlag);
void jsArrayBufferFree(JSRuntime *runtime, void *opaque, void *pointer);
JSValue jsArrayBufferConstructor1(JSContext *context,
                                            JSValueConst new_target,
                                            uint64_t length, uint64_t *max_len);
JSValue jsArrayBufferConstructor(JSContext *context,
                                           JSValueConst new_target,
                                           int argumentCount, JSValueConst *argumentValues);
JSValue jsSharedArrayBufferConstructor(JSContext *context,
                                                  JSValueConst new_target,
                                                  int argumentCount, JSValueConst *argumentValues);
void jsArrayBufferFinalizer(JSRuntime *runtime, JSValue value);
extern const JSCFunctionListEntry jsArrayBufferFunctions[2];
JSValue js_array_buffer_get_byteLength(JSContext *context,
                                              JSValueConst thisValue,
                                              int class_id);
JSValue js_array_buffer_get_maxByteLength(JSContext *context,
                                                 JSValueConst thisValue,
                                                 int class_id);
JSValue jsArrayBufferGetResizable(JSContext *context,
                                             JSValueConst thisValue,
                                             int class_id);
JSArrayBuffer *jsGetArrayBuffer(JSContext *context, JSValueConst object);
BOOL arrayBufferIsResizable(const JSArrayBuffer *abuf);
JSValue jsArrayBufferResize(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues, int class_id);
JSValue jsArrayBufferSlice(JSContext *context,
                                     JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues, int magic);
extern const JSCFunctionListEntry jsArrayBufferPrototypeFunctions[12];

/* builtins/typed_array.c */
BOOL typedArrayIsOob(JSObject *p);
int jsTypedArrayGetLengthUnsafe(JSContext *context, JSValueConst object);
JSValue js_typed_array___speciesCreate(JSContext *context,
                                              JSValueConst thisValue,
                                              int argumentCount, JSValueConst *argumentValues,
                                              BOOL requireMutable);
JSValue jsTypedArrayConstructor(JSContext *context,
                                          JSValueConst new_target,
                                          int argumentCount, JSValueConst *argumentValues,
                                          int classid);
void jsTypedArrayFinalizer(JSRuntime *runtime, JSValue value);
void jsTypedArrayMark(JSRuntime *runtime, JSValueConst value,
                                JS_MarkFunc *markFunction);

/* builtins/weakref.c */
void weakrefDeleteWeakref(JSRuntime *runtime, JSWeakRefHeader *wh);
void finrecDeleteWeakref(JSRuntime *runtime, JSWeakRefHeader *wh);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* QUICKJS_SHARED_H */
