/*
 * QuickJS Javascript Engine
 *
 * forward declarations
 *
 * Internal header of the engine implementation: include "src/internal.h"
 * instead of this file (see quickjs.c for the license).
 */


static JSAtom __JS_NewAtomInit(JSRuntime *runtime, const char *str, int length,
                               int atomType);
static void freeFunctionBytecode(JSRuntime *runtime, JSFunctionBytecode *b);
static JSValue jsCallCFunction(JSContext *context, JSValueConst functionObject,
                                  JSValueConst this_obj,
                                  int argumentCount, JSValueConst *argumentValues, int flags);
static JSValue jsCallBoundFunction(JSContext *context, JSValueConst functionObject,
                                      JSValueConst this_obj,
                                      int argumentCount, JSValueConst *argumentValues, int flags);
static JSValue JS_CallInternal(JSContext *context, JSValueConst functionObject,
                               JSValueConst this_obj, JSValueConst new_target,
                               int argumentCount, JSValue *argumentValues, int flags);
static JSValue jsVmCall(JSContext *callerContext, JSValueConst functionObject,
                           JSObject *p, JSFunctionBytecode *b,
                           JSValueConst this_obj, JSValueConst new_target,
                           int argumentCount, JSValue *argumentValues, int steal,
                           JSAsyncFunctionState *as = NULL,
                           const uint16_t *aidx = NULL, const JSValue *aregs = NULL);
JSValue js_function_hasInstance(JSContext *context, JSValueConst thisValue, int argumentCount, JSValueConst *argumentValues);
static JSValue jsVmResume(JSContext *context, JSAsyncFunctionState *s);
static BOOL jsVmReady(JSContext *context, JSFunctionBytecode *b);
static JSValue jsModuleInitializeCall(JSContext *context, JSValueConst functionObject);
static void jsVmFree(JSRuntime *runtime, JSFunctionBytecode *b);
static void jsVmMark(JSRuntime *runtime, JSFunctionBytecode *b, JS_MarkFunc *markFunction);
static JSValue JS_CallConstructorInternal(JSContext *context,
                                          JSValueConst functionObject,
                                          JSValueConst new_target,
                                          int argumentCount, JSValue *argumentValues, int flags);
static void jsArrayFinalizer(JSRuntime *runtime, JSValue value);
static void jsArrayMark(JSRuntime *runtime, JSValueConst value, JS_MarkFunc *markFunction);
static void jsMappedArgumentsFinalizer(JSRuntime *runtime, JSValue value);
static void jsMappedArgumentsMark(JSRuntime *runtime, JSValueConst value, JS_MarkFunc *markFunction);
static void jsObjectDataFinalizer(JSRuntime *runtime, JSValue value);
static void jsObjectDataMark(JSRuntime *runtime, JSValueConst value, JS_MarkFunc *markFunction);
static void jsCFunctionFinalizer(JSRuntime *runtime, JSValue value);
static void jsCFunctionMark(JSRuntime *runtime, JSValueConst value, JS_MarkFunc *markFunction);
static void jsBoundFunctionFinalizer(JSRuntime *runtime, JSValue value);
static void jsBoundFunctionMark(JSRuntime *runtime, JSValueConst value,
                                JS_MarkFunc *markFunction);
static void jsForInIteratorFinalizer(JSRuntime *runtime, JSValue value);
static void jsForInIteratorMark(JSRuntime *runtime, JSValueConst value,
                                JS_MarkFunc *markFunction);
static void jsGeneratorFinalizer(JSRuntime *runtime, JSValue object);
static void jsGeneratorMark(JSRuntime *runtime, JSValueConst value,
                                JS_MarkFunc *markFunction);
static void jsGlobalObjectFinalizer(JSRuntime *runtime, JSValue object);
static void jsGlobalObjectMark(JSRuntime *runtime, JSValueConst value,
                                  JS_MarkFunc *markFunction);

static int JS_ToFloat64Free(JSContext *context, double *pres, JSValue value);
static void gcDecref(JSRuntime *runtime);

static BOOL jsStrictEq(JSContext *context, JSValueConst op1, JSValueConst op2);
static JSProperty *addProperty(JSContext *context,
                                JSObject *p, JSAtom property, int propertyFlags);
static void freeProperty(JSRuntime *runtime, JSProperty *propertySlot, int propertyFlags);
static int JS_ToBigInt64Free(JSContext *context, int64_t *pres, JSValue value);

static int JS_CreateProperty(JSContext *context, JSObject *p,
                             JSAtom property, JSValueConst value,
                             JSValueConst getter, JSValueConst setter,
                             int flags);
static int jsStringMemcmp(const JSString *p1, int pos1, const JSString *p2,
                            int pos2, int length);
static JSVarRef *jsCreateVariableReference(JSContext *context, BOOL isLexical);
static JSVarRef *getVariableReference(JSContext *context, JSStackFrame *frame, int variableIndex,
                             BOOL isArgument);
static void __async_func_free(JSRuntime *runtime, JSAsyncFunctionState *s);
static void asyncFunctionFree(JSRuntime *runtime, JSAsyncFunctionState *s);
static JSValue jsGeneratorFunctionCall(JSContext *context, JSValueConst functionObject,
                                          JSValueConst this_obj,
                                          int argumentCount, JSValueConst *argumentValues,
                                          int flags);
static JSValue JS_EvalInternal(JSContext *context, JSValueConst this_obj,
                               const char *input, size_t inputLength,
                               const char *filename, int flags, int scopeIndex);
static JSValue jsImportMeta(JSContext *context);
static JSValue jsDynamicImport(JSContext *context, JSValueConst specifier, JSValueConst options);
static void freeVariableReference(JSRuntime *runtime, JSVarRef *variableReference);
static BOOL jsStringEq(JSContext *context,
                         const JSString *p1, const JSString *p2);
static BOOL JS_NumberIsNegativeOrMinusZero(JSContext *context, JSValueConst value);
static JSValue JS_ToNumberFree(JSContext *context, JSValue value);
static int jsShapePrepareUpdate(JSContext *context, JSObject *p,
                                   JSShapeProperty **pprs);
static int initializeShapeHash(JSRuntime *runtime);
static void jsCFunctionDataFinalizer(JSRuntime *runtime, JSValue value);
static void jsCFunctionDataMark(JSRuntime *runtime, JSValueConst value,
                                    JS_MarkFunc *markFunction);
static JSValue jsCFunctionDataCall(JSContext *context, JSValueConst functionObject,
                                       JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues, int flags);
static JSAtom jsSymbolToAtom(JSContext *context, JSValueConst value);
static void addGcObject(JSRuntime *runtime, JSGCObjectHeader *h,
                          JSGCObjectTypeEnum type);
static void removeGcObject(JSGCObjectHeader *h);
static JSValue jsInstantiatePrototype(JSContext *context, JSObject *p, JSAtom atom, void *opaque);
static JSValue jsModuleNanosecondsAutoinit(JSContext *context, JSObject *p, JSAtom atom,
                                 void *opaque);
static JSValue JS_InstantiateFunctionListItem2(JSContext *context, JSObject *p,
                                               JSAtom atom, void *opaque);
static JSVarRef *jsGlobalObjectFindUninitializedVariable(JSContext *context, JSObject *p,
                                                         JSAtom atom, BOOL isLexical);


JS_FWD_STATIC_CONST JSClassExoticMethods jsArgumentsExoticMethods;
JS_FWD_STATIC_CONST JSClassExoticMethods jsModuleNanosecondsExoticMethods;
static JSClassID jsClassIdAllocate = JS_CLASS_INIT_COUNT;
