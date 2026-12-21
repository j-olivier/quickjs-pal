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
extern const uint16_t js_malloc_block_sizes[JS_MALLOC_BLOCK_SIZE_COUNT];

/* core/runtime.c */
void *js_malloc_array(JSContext *ctx, size_t nmemb, size_t elem_size);
void *js_mallocz_array(JSContext *ctx, size_t nmemb, size_t elem_size);
void *js_realloc_array(JSContext *ctx, void *ptr, size_t nmemb, size_t elem_size, size_t *pslack);
no_inline int __js_expand_array_realloc(JSContext *ctx, void **parray,
                                               int elem_size, int *psize, int req_size, int min_size);
no_inline int __js_expand_array_static_realloc(JSContext *ctx, void **parray,
                                                      int elem_size, int *psize, int req_size,
                                                      void *static_array);
int init_class_range(JSRuntime *rt, JSClassShortDef const *tab,
                            int start, int count);
int JS_EnqueueJob2(JSContext *ctx, JSJobFunc *job_func,
                          int argc, JSValueConst *argv, BOOL no_exception);
JSString *js_alloc_string(JSContext *ctx, int max_len, int is_wide_char);

/* core/atom.c */
uint32_t hash_string(const JSString *str, uint32_t h);
uint32_t hash_string_rope(JSValueConst val, uint32_t h);
JSAtom js_get_atom_index(JSRuntime *rt, JSAtomStruct *p);
JSValue JS_NewSymbolInternal(JSContext *ctx, JSString *p, int atom_type);
const char *JS_AtomGetStrRT(JSRuntime *rt, char *buf, int buf_size,
                                   JSAtom atom);
const char *JS_AtomGetStr(JSContext *ctx, char *buf, int buf_size, JSAtom atom);

/* core/class.c */
void js_pal_mutex_lazy_init(JSPal *pal, pthread_mutex_t *mutex, uint32_t *state);

/* core/string.c */
JSValue js_new_string8_len(JSContext *ctx, const char *buf, int len);
JSValue js_new_string8(JSContext *ctx, const char *buf);
JSValue js_new_string16_len(JSContext *ctx, const uint16_t *buf, int len);
JSValue js_new_string_char(JSContext *ctx, uint16_t c);
JSValue js_sub_string(JSContext *ctx, JSString *p, int start, int end);
int string_buffer_init2(JSContext *ctx, StringBuffer *s, int size,
                               int is_wide);
void string_buffer_free(StringBuffer *s);
int string_buffer_putc8(StringBuffer *s, uint32_t c);
int string_buffer_putc16(StringBuffer *s, uint32_t c);
int string_buffer_putc_slow(StringBuffer *s, uint32_t c);
int string_getc(const JSString *p, int *pidx);
int string_buffer_write8(StringBuffer *s, const uint8_t *p, int len);
int string_buffer_puts8(StringBuffer *s, const char *str);
int string_buffer_concat(StringBuffer *s, const JSString *p,
                                uint32_t from, uint32_t to);
int string_buffer_concat_value(StringBuffer *s, JSValueConst v);
int string_buffer_concat_value_free(StringBuffer *s, JSValue v);
int string_buffer_fill(StringBuffer *s, int c, int count);
JSValue string_buffer_end(StringBuffer *s);
JSValue JS_ConcatString3(JSContext *ctx, const char *str1,
                                JSValue str2, const char *str3);
int js_string_compare(JSContext *ctx,
                             const JSString *p1, const JSString *p2);
JSValue JS_ConcatString(JSContext *ctx, JSValue op1, JSValue op2);

/* core/shape.c */
uint32_t shape_hash(uint32_t h, uint32_t val);
no_inline JSShape *js_new_shape2(JSContext *ctx, JSObject *proto,
                                        int hash_size, int prop_size);
JSShape *js_dup_shape(JSShape *sh);
int add_shape_property(JSContext *ctx, JSShape **psh,
                              JSObject *p, JSAtom atom, int prop_flags);
JSValue JS_NewObjectFromShape(JSContext *ctx, JSShape *sh, JSClassID class_id,
                                     JSProperty *props);
JSObject *get_proto_obj(JSValueConst proto_val);
JSValue JS_NewObjectProtoClassAlloc(JSContext *ctx, JSValueConst proto_val,
                                           JSClassID class_id, int n_alloc_props);
int JS_SetObjectData(JSContext *ctx, JSValueConst obj, JSValue val);
void js_function_set_properties(JSContext *ctx, JSValueConst func_obj,
                                       JSAtom name, int len);
BOOL js_class_has_bytecode(JSClassID class_id);
JSValue JS_NewCFunction3(JSContext *ctx, JSCFunction *func,
                                const char *name,
                                int length, JSCFunctionEnum cproto, int magic,
                                JSValueConst proto_val, int n_fields);
void js_bytecode_function_finalizer(JSRuntime *rt, JSValue val);
void js_bytecode_function_mark(JSRuntime *rt, JSValueConst val,
                                      JS_MarkFunc *mark_func);

/* core/exception.c */
void build_backtrace(JSContext *ctx, JSValueConst error_val,
                            const char *filename, int line_num, int col_num,
                            int backtrace_flags);
JSValue JS_ThrowError(JSContext *ctx, JSErrorEnum error_num,
                             const char *fmt, va_list ap);
int __attribute__((format(printf, 3, 4))) JS_ThrowTypeErrorOrFalse(JSContext *ctx, int flags, const char *fmt, ...);
JSValue JS_ThrowStackOverflow(JSContext *ctx);
JSValue JS_ThrowTypeErrorNotAnObject(JSContext *ctx);
JSValue JS_ThrowTypeErrorNotAConstructor(JSContext *ctx,
                                                JSValueConst func_obj);
JSValue JS_ThrowTypeErrorInvalidClass(JSContext *ctx, int class_id);
void JS_ThrowInterrupted(JSContext *ctx);
no_inline __exception int __js_poll_interrupts(JSContext *ctx);

/* core/property.c */
void JS_SetImmutablePrototype(JSContext *ctx, JSValueConst obj);
int JS_SetPrototypeInternal(JSContext *ctx, JSValueConst obj,
                                   JSValueConst proto_val,
                                   BOOL throw_flag);
JSValue JS_GetPrototypeFree(JSContext *ctx, JSValue obj);
uint32_t js_string_obj_get_length(JSContext *ctx,
                                         JSValueConst obj);
int __exception JS_GetOwnPropertyNamesInternal(JSContext *ctx,
                                                      JSPropertyEnum **ptab,
                                                      uint32_t *plen,
                                                      JSObject *p, int flags);
int JS_GetOwnPropertyInternal(JSContext *ctx, JSPropertyDescriptor *desc,
                                     JSObject *p, JSAtom prop);
JSValue JS_GetPropertyValue(JSContext *ctx, JSValueConst this_obj,
                                   JSValue prop);
int JS_TryGetProperty(JSContext *ctx, JSValueConst obj, JSAtom prop, JSValue *pval);
int JS_TryGetPropertyInt64(JSContext *ctx, JSValueConst obj, int64_t idx, JSValue *pval);
JSValue JS_GetPropertyInt64(JSContext *ctx, JSValueConst obj, int64_t idx);
int delete_property(JSContext *ctx, JSObject *p, JSAtom atom);
int expand_fast_array(JSContext *ctx, JSObject *p, uint32_t new_len);
JSValue js_allocate_fast_array(JSContext *ctx, int64_t len);
JSValue js_create_array(JSContext *ctx, int len, JSValueConst *tab);
JSValue js_create_array_free(JSContext *ctx, int len, JSValue *tab);
void js_free_desc(JSContext *ctx, JSPropertyDescriptor *desc);
int JS_SetPropertyValue(JSContext *ctx, JSValueConst this_obj,
                               JSValue prop, JSValue val, int flags);
BOOL check_define_prop_flags(int prop_flags, int flags);
int JS_DefinePropertyValueC(JSContext *ctx, JSValueConst this_obj,
                            JSAtom prop, JSValueConst  val, int flags);
int JS_DefinePropertyValueValue(JSContext *ctx, JSValueConst this_obj,
                                JSValue prop, JSValue val, int flags);
int JS_DefinePropertyValueInt64(JSContext *ctx, JSValueConst this_obj,
                                int64_t idx, JSValue val, int flags);
int JS_CreateDataPropertyUint32(JSContext *ctx, JSValueConst this_obj,
                                       int64_t idx, JSValue val, int flags);
int JS_DeletePropertyInt64(JSContext *ctx, JSValueConst obj, int64_t idx, int flags);
BOOL JS_IsCFunction(JSContext *ctx, JSValueConst val, JSCFunction *func, int magic);
JSValue JS_ToPrimitiveFree(JSContext *ctx, JSValue val, int hint);
int JS_ToBoolFree(JSContext *ctx, JSValue val);
int skip_spaces(const char *pc);

/* core/bigint.c */
JSBigInt *js_bigint_new(JSContext *ctx, int len);
JSBigInt *js_bigint_set_short(JSBigIntBuf *buf, JSValueConst val);
JSBigInt *js_bigint_normalize(JSContext *ctx, JSBigInt *a);
JSBigInt *js_bigint_extend(JSContext *ctx, JSBigInt *r,
                                  js_limb_t op1);
double js_bigint_to_float64(JSContext *ctx, const JSBigInt *a);
JSBigInt *js_bigint_from_float64(JSContext *ctx, int *pres, double a1);
JSValue js_bigint_to_string1(JSContext *ctx, JSValueConst val, int radix);
JSValue JS_CompactBigInt(JSContext *ctx, JSBigInt *p);

/* core/convert.c */
JSValue js_atof(JSContext *ctx, const char *str, const char **pp,
                       int radix, int flags);
JSValue JS_ToNumeric(JSContext *ctx, JSValueConst val);
__exception int __JS_ToFloat64Free(JSContext *ctx, double *pres,
                                          JSValue val);
JSValue JS_ToNumber(JSContext *ctx, JSValueConst val);
__maybe_unused JSValue JS_ToIntegerFree(JSContext *ctx, JSValue val);
int JS_ToInt32Clamp(JSContext *ctx, int *pres, JSValueConst val,
                           int min, int max, int min_offset);
int JS_ToInt64Sat(JSContext *ctx, int64_t *pres, JSValueConst val);
int JS_ToInt64SatF(JSContext *ctx, int64_t *pres, JSValueConst val);
int JS_ToInt64Clamp(JSContext *ctx, int64_t *pres, JSValueConst val,
                    int64_t min, int64_t max, int64_t neg_offset);
int JS_ToInt32Free(JSContext *ctx, int32_t *pres, JSValue val);
int JS_ToUint8ClampFree(JSContext *ctx, int32_t *pres, JSValue val);
__exception int JS_ToArrayLengthFree(JSContext *ctx, uint32_t *plen,
                                            JSValue val, BOOL is_array_ctor);
BOOL is_safe_integer(double d);
__exception int JS_ToLengthFree(JSContext *ctx, int64_t *plen,
                                       JSValue val);
int JS_NumberIsInteger(JSContext *ctx, JSValueConst val);
JSValue js_dtoa2(JSContext *ctx,
                        double d, int radix, int n_digits, int flags);
JSValue JS_ToStringFree(JSContext *ctx, JSValue val);
JSValue JS_ToLocaleStringFree(JSContext *ctx, JSValue val,
                                     int argc, JSValueConst *argv);
JSValue JS_ToStringCheckObject(JSContext *ctx, JSValueConst val);

/* core/print.c */
void js_print_atom(JSPrintValueState *s, JSAtom atom);
uint32_t map_get_size(JSMapState *s);

/* debug/dump.c */
void js_dump_value_write(void *opaque, const char *buf, size_t len);
__maybe_unused void print_atom(JSContext *ctx, JSAtom atom);
__maybe_unused void JS_DumpValue(JSContext *ctx, const char *str, JSValueConst val);
__maybe_unused void JS_DumpObjectHeader(JSRuntime *rt);
__maybe_unused void JS_DumpObject(JSRuntime *rt, JSObject *p);
__maybe_unused void JS_DumpGCObject(JSRuntime *rt, JSGCObjectHeader *p);
__maybe_unused void JS_DumpString(JSRuntime *rt, const JSString *p);
__maybe_unused void JS_DumpAtoms(JSRuntime *rt);
__maybe_unused void JS_DumpShapes(JSRuntime *rt);

/* core/operator.c */
double js_pow(double a, double b);
JSValue JS_StringToBigIntErr(JSContext *ctx, JSValue val);
JSValue JS_ToBigIntFree(JSContext *ctx, JSValue val);
JSValue JS_ToBigInt(JSContext *ctx, JSValueConst val);
BOOL js_strict_eq2(JSContext *ctx, JSValueConst op1, JSValueConst op2,
                          JSStrictEqModeEnum eq_mode);
BOOL js_same_value(JSContext *ctx, JSValueConst op1, JSValueConst op2);
BOOL js_same_value_zero(JSContext *ctx, JSValueConst op1, JSValueConst op2);

/* vm/vm_helpers.c */
JSValue js_throw_type_error(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv);
JSValue js_function_proto_fileName(JSContext *ctx,
                                          JSValueConst this_val);
JSValue js_function_proto_lineNumber(JSContext *ctx,
                                            JSValueConst this_val, int is_col);
JSValue JS_GetIterator2(JSContext *ctx, JSValueConst obj,
                               JSValueConst method);
JSValue JS_IteratorNext3(JSContext *ctx, JSValueConst enum_obj,
                                JSValueConst method,
                                int argc, JSValueConst *argv, int *pdone,
                                BOOL check_object);
JSValue JS_IteratorNext2(JSContext *ctx, JSValueConst enum_obj,
                                JSValueConst method,
                                int argc, JSValueConst *argv, int *pdone);
JSValue JS_IteratorGetCompleteValue(JSContext *ctx, JSValueConst obj,
                                           BOOL *pdone);
JSValue js_create_iterator_result(JSContext *ctx,
                                         JSValue val,
                                         BOOL done);
BOOL js_get_fast_array(JSContext *ctx, JSValueConst obj,
                              JSValue **arrpp, uint32_t *countp);
__exception int JS_CopyDataProperties(JSContext *ctx,
                                             JSValueConst target,
                                             JSValueConst source0,
                                             JSValueConst excluded,
                                             BOOL setprop);
JSValueConst JS_GetActiveFunction(JSContext *ctx);
extern const uint16_t func_kind_to_class_id[4];

/* vm/interpreter.c */
JSValue JS_CallFree(JSContext *ctx, JSValue func_obj, JSValueConst this_obj,
                           int argc, JSValueConst *argv);
JSContext *JS_GetFunctionRealm(JSContext *ctx, JSValueConst func_obj);
JSValue JS_InvokeFree(JSContext *ctx, JSValue this_val, JSAtom atom,
                             int argc, JSValueConst *argv);

/* vm/generator.c */
JSValue js_generator_next(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv,
                                 BOOL *pdone, int magic);
void js_async_function_resolve_finalizer(JSRuntime *rt, JSValue val);
void js_async_function_resolve_mark(JSRuntime *rt, JSValueConst val,
                                           JS_MarkFunc *mark_func);
JSValue js_async_function_resolve_call(JSContext *ctx,
                                              JSValueConst func_obj,
                                              JSValueConst this_obj,
                                              int argc, JSValueConst *argv,
                                              int flags);
JSValue js_async_function_call(JSContext *ctx, JSValueConst func_obj,
                                      JSValueConst this_obj,
                                      int argc, JSValueConst *argv, int flags);
void js_async_generator_finalizer(JSRuntime *rt, JSValue obj);
void js_async_generator_mark(JSRuntime *rt, JSValueConst val,
                                    JS_MarkFunc *mark_func);
JSValue js_async_generator_next(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv,
                                       int magic);
JSValue js_async_generator_function_call(JSContext *ctx, JSValueConst func_obj,
                                                JSValueConst this_obj,
                                                int argc, JSValueConst *argv,
                                                int flags);

/* compiler/compile.c */
JSValue __JS_EvalInternal(JSContext *ctx, JSValueConst this_obj,
                                 const char *input, size_t input_len,
                                 const char *filename, int flags, int scope_idx);
JSValue JS_EvalObject(JSContext *ctx, JSValueConst this_obj,
                             JSValueConst val, int flags, int scope_idx);

/* core/cfunction.c */
int check_function(JSContext *ctx, JSValueConst obj);
int check_exception_free(JSContext *ctx, JSValue obj);
JSValue JS_NewObjectProtoList(JSContext *ctx, JSValueConst proto,
                                     const JSCFunctionListEntry *fields, int n_fields);
int JS_SetConstructor2(JSContext *ctx,
                              JSValueConst func_obj,
                              JSValueConst proto,
                              int proto_flags, int ctor_flags);
JSValue js_global_eval(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv);
JSValue js_global_isNaN(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv);
JSValue js_global_isFinite(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv);

/* builtins/object.c */
JSValue JS_ToObjectFree(JSContext *ctx, JSValue val);
int js_obj_to_desc(JSContext *ctx, JSPropertyDescriptor *d,
                          JSValueConst desc);
JSValue js_object_constructor(JSContext *ctx, JSValueConst new_target,
                                     int argc, JSValueConst *argv);
JSValue js_object_getPrototypeOf(JSContext *ctx, JSValueConst this_val,
                                        int argc, JSValueConst *argv, int magic);
JSValue js_object_defineProperty(JSContext *ctx, JSValueConst this_val,
                                        int argc, JSValueConst *argv, int magic);
JSValue js_object_getOwnPropertyDescriptor(JSContext *ctx, JSValueConst this_val,
                                                  int argc, JSValueConst *argv, int magic);
JSValue JS_GetOwnPropertyNames2(JSContext *ctx, JSValueConst obj1,
                                       int flags, int kind);
JSValue js_object_keys(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv, int kind);
JSValue js_object_isExtensible(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv, int reflect);
JSValue js_object_preventExtensions(JSContext *ctx, JSValueConst this_val,
                                           int argc, JSValueConst *argv, int reflect);
JSValue js_object_toString(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv);
JSValue js_object_seal(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv, int freeze_flag);
JSValue JS_SpeciesConstructor(JSContext *ctx, JSValueConst obj,
                                     JSValueConst defaultConstructor);
extern const JSCFunctionListEntry js_object_funcs[23];
extern const JSCFunctionListEntry js_object_proto_funcs[11];

/* builtins/function.c */
JSValue js_function_proto(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv);
JSValue js_function_constructor(JSContext *ctx, JSValueConst new_target,
                                       int argc, JSValueConst *argv, int magic);
__exception int js_get_length32(JSContext *ctx, uint32_t *pres,
                                       JSValueConst obj);
__exception int js_get_length64(JSContext *ctx, int64_t *pres,
                                       JSValueConst obj);
void free_arg_list(JSContext *ctx, JSValue *tab, uint32_t len);
JSValue *build_arg_list(JSContext *ctx, uint32_t *plen,
                               JSValueConst array_arg);
JSValue js_function_apply(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv, int magic);
extern const JSCFunctionListEntry js_function_proto_funcs[8];

/* builtins/error.c */
JSValue js_error_constructor(JSContext *ctx, JSValueConst new_target,
                                    int argc, JSValueConst *argv, int magic);
extern const JSCFunctionListEntry js_error_proto_funcs[4];
extern const JSCFunctionListEntry js_native_error_proto_funcs[18];
extern const JSCFunctionListEntry js_error_funcs[1];
JSValue js_aggregate_error_constructor(JSContext *ctx,
                                              JSValueConst errors);

/* builtins/array.c */
JSValue js_array_constructor(JSContext *ctx, JSValueConst new_target,
                                    int argc, JSValueConst *argv);
void js_array_from_async_finalizer(JSRuntime *rt, JSValue val);
void js_array_from_async_mark(JSRuntime *rt, JSValueConst val,
                                     JS_MarkFunc *mark_func);
JSValue js_get_this(JSContext *ctx,
                           JSValueConst this_val);
extern const JSCFunctionListEntry js_array_funcs[5];
JSValue js_array_at(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv);
JSValue js_array_with(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv);
JSValue js_array_concat(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv);
JSValue js_array_every(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv, int special);
JSValue js_array_reduce(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv, int special);
JSValue js_array_fill(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv);
JSValue js_array_includes(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv);
JSValue js_array_indexOf(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv);
JSValue js_array_lastIndexOf(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv);
JSValue js_array_find(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv, int mode);
JSValue js_array_toString(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv);
JSValue js_array_join(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv, int toLocaleString);
JSValue js_array_pop(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv, int shift);
JSValue js_array_push(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv, int unshift);
JSValue js_array_reverse(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv);
JSValue js_array_toReversed(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv);
JSValue js_array_slice(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv);
JSValue js_array_splice(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv);
JSValue js_array_toSpliced(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv);
JSValue js_array_copyWithin(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv);
JSValue js_array_flatten(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv, int map);
JSValue js_array_sort(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv);
JSValue js_array_toSorted(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv);
void js_array_iterator_finalizer(JSRuntime *rt, JSValue val);
void js_array_iterator_mark(JSRuntime *rt, JSValueConst val,
                                   JS_MarkFunc *mark_func);
JSValue js_create_array_iterator(JSContext *ctx, JSValueConst this_val,
                                        int argc, JSValueConst *argv, int magic);
JSValue js_array_iterator_next(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv,
                                      BOOL *pdone, int magic);

/* builtins/iterator.c */
void js_iterator_wrap_finalizer(JSRuntime *rt, JSValue val);
void js_iterator_wrap_mark(JSRuntime *rt, JSValueConst val,
                                  JS_MarkFunc *mark_func);
extern const JSCFunctionListEntry js_iterator_wrap_proto_funcs[2];
JSValue js_iterator_constructor_getset(JSContext *ctx,
                                              JSValueConst this_val,
                                              int argc, JSValueConst *argv,
                                              int magic,
                                              JSValue *func_data);
JSValue js_iterator_constructor(JSContext *ctx, JSValueConst new_target,
                                       int argc, JSValueConst *argv);
void js_iterator_concat_finalizer(JSRuntime *rt, JSValue val);
void js_iterator_concat_mark(JSRuntime *rt, JSValueConst val,
                                    JS_MarkFunc *mark_func);
void js_iterator_zip_finalizer(JSRuntime *rt, JSValue val);
void js_iterator_zip_mark(JSRuntime *rt, JSValueConst val,
                                 JS_MarkFunc *mark_func);
JSValue js_iterator_proto_iterator(JSContext *ctx, JSValueConst this_val,
                                          int argc, JSValueConst *argv);
JSValue js_async_iterator_proto_dispose(JSContext *ctx,
                                               JSValueConst this_val,
                                               int argc, JSValueConst *argv);
void js_iterator_helper_finalizer(JSRuntime *rt, JSValue val);
void js_iterator_helper_mark(JSRuntime *rt, JSValueConst val,
                                   JS_MarkFunc *mark_func);
extern const JSCFunctionListEntry js_iterator_funcs[4];
extern const JSCFunctionListEntry js_iterator_proto_funcs[18];
extern const JSCFunctionListEntry js_iterator_helper_proto_funcs[3];
extern const JSCFunctionListEntry js_array_proto_funcs[40];
extern const JSCFunctionListEntry js_array_iterator_proto_funcs[2];

/* builtins/number.c */
JSValue js_number_constructor(JSContext *ctx, JSValueConst new_target,
                                     int argc, JSValueConst *argv);
extern const JSCFunctionListEntry js_number_funcs[14];
int js_get_radix(JSContext *ctx, JSValueConst val);
extern const JSCFunctionListEntry js_number_proto_funcs[6];
JSValue js_parseInt(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv);
JSValue js_parseFloat(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv);
JSValue js_boolean_constructor(JSContext *ctx, JSValueConst new_target,
                                     int argc, JSValueConst *argv);
extern const JSCFunctionListEntry js_boolean_proto_funcs[2];

/* builtins/string.c */
extern const JSClassExoticMethods js_string_exotic_methods;
JSValue js_string_constructor(JSContext *ctx, JSValueConst new_target,
                                     int argc, JSValueConst *argv);
int string_indexof_char(JSString *p, int c, int from);
int64_t string_advance_index(JSString *p, int64_t index, BOOL unicode);
int js_string_find_invalid_codepoint(JSString *p);
int js_string_GetSubstitution(JSContext *ctx,
                                     StringBuffer *b,
                                     JSValueConst matched,
                                     JSString *sp,
                                     uint32_t position,
                                     JSValueConst captures_val,
                                     JSValueConst namedCaptures,
                                     JSValueConst rep,
                                     uint8_t **captures,
                                     uint32_t captures_len);
extern const JSCFunctionListEntry js_string_funcs[3];
extern const JSCFunctionListEntry js_string_proto_funcs[50];
extern const JSCFunctionListEntry js_string_iterator_proto_funcs[2];

/* builtins/math.c */
void js_random_init(JSContext *ctx);
extern const JSCFunctionListEntry js_math_obj[1];
int getTimezoneOffset(int64_t time, JSPal *pal);
JSValue js___date_create(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv);

/* builtins/regexp.c */
void js_regexp_finalizer(JSRuntime *rt, JSValue val);
JSValue JS_NewRegexp(JSContext *ctx, JSValue pattern, JSValue bc);
int js_is_regexp(JSContext *ctx, JSValueConst obj);
void js_regexp_string_iterator_finalizer(JSRuntime *rt, JSValue val);
void js_regexp_string_iterator_mark(JSRuntime *rt, JSValueConst val,
                                           JS_MarkFunc *mark_func);

/* builtins/proxy.c */
extern const JSCFunctionListEntry js_reflect_obj[1];
JSValue JS_ThrowTypeErrorRevokedProxy(JSContext *ctx);
int js_resolve_proxy(JSContext *ctx, JSValueConst *pval, BOOL throw_exception);
JSValue js_symbol_constructor(JSContext *ctx, JSValueConst new_target,
                                     int argc, JSValueConst *argv);
extern const JSCFunctionListEntry js_symbol_proto_funcs[5];
extern const JSCFunctionListEntry js_symbol_funcs[17];

/* builtins/collection.c */
BOOL js_weakref_is_target(JSValueConst val);
BOOL js_weakref_is_live(JSValueConst val);
void js_weakref_free(JSRuntime *rt, JSValue val);
JSValue js_weakref_new(JSContext *ctx, JSValueConst val);
void map_delete_weakrefs(JSRuntime *rt, JSWeakRefHeader *wh);
JSValue js_object_groupBy(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv, int is_map);
void js_map_finalizer(JSRuntime *rt, JSValue val);
void js_map_mark(JSRuntime *rt, JSValueConst val, JS_MarkFunc *mark_func);
void js_map_iterator_finalizer(JSRuntime *rt, JSValue val);
void js_map_iterator_mark(JSRuntime *rt, JSValueConst val,
                                 JS_MarkFunc *mark_func);
extern const JSCFunctionListEntry js_generator_function_proto_funcs[1];
extern const JSCFunctionListEntry js_generator_proto_funcs[4];

/* builtins/disposable.c */
JSValue js_new_suppressed_error(JSContext *ctx, JSValueConst error,
                                       JSValueConst suppressed);
JSValue js_sync_dispose_wrapper(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv,
                                       int magic, JSValue *func_data);
JSValue js_disposable_stack_constructor(JSContext *ctx,
                                               JSValueConst new_target,
                                               int argc, JSValueConst *argv,
                                               int class_id);
void js_disposable_stack_finalizer(JSRuntime *rt, JSValue val);
void js_disposable_stack_mark(JSRuntime *rt, JSValueConst val,
                                     JS_MarkFunc *mark_func);
JSValue js_async_dispose_to_undef(JSContext *ctx, JSValueConst this_val,
                                         int argc, JSValueConst *argv,
                                         int magic, JSValue *func_data);
extern const JSCFunctionListEntry js_disposable_stack_proto_funcs[8];
extern const JSCFunctionListEntry js_async_disposable_stack_proto_funcs[8];

/* builtins/promise.c */
JSValue js_promise_resolve(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv, int magic);
__exception int perform_promise_then(JSContext *ctx,
                                            JSValueConst promise,
                                            JSValueConst *resolve_reject,
                                            JSValueConst *cap_resolving_funcs);
JSValue js_promise_then(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv);
JSValue JS_CreateAsyncFromSyncIterator(JSContext *ctx,
                                              JSValueConst sync_iter);

/* builtins/global.c */
extern const JSCFunctionListEntry js_global_funcs[15];

/* builtins/date.c */
JSValue get_date_string(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv, int magic);

/* builtins/bigint.c */
int JS_AddIntrinsicBasicObjects(JSContext *ctx);

/* builtins/arraybuffer.c */
extern const uint8_t typed_array_size_log2[JS_TYPED_ARRAY_COUNT];
JSValue js_array_buffer_constructor3(JSContext *ctx,
                                            JSValueConst new_target,
                                            uint64_t len, uint64_t *max_len,
                                            JSClassID class_id,
                                            uint8_t *buf,
                                            JSFreeArrayBufferDataFunc *free_func,
                                            void *opaque, BOOL alloc_flag);
void js_array_buffer_free(JSRuntime *rt, void *opaque, void *ptr);
JSValue js_array_buffer_constructor1(JSContext *ctx,
                                            JSValueConst new_target,
                                            uint64_t len, uint64_t *max_len);
JSValue js_array_buffer_constructor(JSContext *ctx,
                                           JSValueConst new_target,
                                           int argc, JSValueConst *argv);
JSValue js_shared_array_buffer_constructor(JSContext *ctx,
                                                  JSValueConst new_target,
                                                  int argc, JSValueConst *argv);
void js_array_buffer_finalizer(JSRuntime *rt, JSValue val);
extern const JSCFunctionListEntry js_array_buffer_funcs[2];
JSValue JS_ThrowTypeErrorDetachedArrayBuffer(JSContext *ctx);
JSValue JS_ThrowTypeErrorImmutableArrayBuffer(JSContext *ctx);
JSValue JS_ThrowTypeErrorArrayBufferOOB(JSContext *ctx);
JSValue js_array_buffer_get_byteLength(JSContext *ctx,
                                              JSValueConst this_val,
                                              int class_id);
JSValue js_array_buffer_get_maxByteLength(JSContext *ctx,
                                                 JSValueConst this_val,
                                                 int class_id);
JSValue js_array_buffer_get_resizable(JSContext *ctx,
                                             JSValueConst this_val,
                                             int class_id);
JSArrayBuffer *js_get_array_buffer(JSContext *ctx, JSValueConst obj);
BOOL array_buffer_is_resizable(const JSArrayBuffer *abuf);
JSValue js_array_buffer_resize(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv, int class_id);
JSValue js_array_buffer_slice(JSContext *ctx,
                                     JSValueConst this_val,
                                     int argc, JSValueConst *argv, int magic);
extern const JSCFunctionListEntry js_array_buffer_proto_funcs[12];

/* builtins/typed_array.c */
BOOL typed_array_is_oob(JSObject *p);
int js_typed_array_get_length_unsafe(JSContext *ctx, JSValueConst obj);
JSValue js_typed_array___speciesCreate(JSContext *ctx,
                                              JSValueConst this_val,
                                              int argc, JSValueConst *argv,
                                              BOOL require_mutable);
JSValue js_typed_array_constructor(JSContext *ctx,
                                          JSValueConst new_target,
                                          int argc, JSValueConst *argv,
                                          int classid);
void js_typed_array_finalizer(JSRuntime *rt, JSValue val);
void js_typed_array_mark(JSRuntime *rt, JSValueConst val,
                                JS_MarkFunc *mark_func);
void js_atomics_free_waiters(JSRuntime *rt);

/* builtins/weakref.c */
void weakref_delete_weakref(JSRuntime *rt, JSWeakRefHeader *wh);
void finrec_delete_weakref(JSRuntime *rt, JSWeakRefHeader *wh);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* QUICKJS_SHARED_H */
