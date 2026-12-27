/*
 * Register VM opcode list. Included more than once with REGOP defined:
 *   REGOP(id, class, flags, const kind, A, B, C)
 *
 * Operand shorthands (defined by the includer that needs them):
 *   RD(t) written register   RU(t) read register   RT(t) taken (moved-from)
 *   RNO   operand not used
 * Types: i32 u32 i64 u64 f32 f64 boolean any ref.
 * Class, flags and const kind are written without their enum prefix.
 *
 * Initial set: any, i32, f64, boolean and ref. The u32, i64, u64 and f32
 * families are added with the typed-family step.
 */

/* ---- families (macro only to avoid repeating the typed rows) ---- */
#define REGOP_INT_BIN(op)  REGOP(op##_i32, R3, 0, none, RD(i32), RU(i32), RU(i32))
#define REGOP_INT_BINT(op) REGOP(op##_i32, R3, RF_THROWS, none, RD(i32), RU(i32), RU(i32))
#define REGOP_F64_BIN(op)  REGOP(op##_f64, R3, 0, none, RD(f64), RU(f64), RU(f64))
#define REGOP_ANY_BIN(op)  REGOP(op##_any, R3, RF_THROWS, none, RD(any), RU(any), RU(any))
#define REGOP_ANY_UN(op)   REGOP(op##_any, R2, RF_THROWS, none, RD(any), RU(any), RNO)
#define REGOP_CMP_I32(op)  REGOP(op##_i32, R3, 0, none, RD(boolean), RU(i32), RU(i32))
#define REGOP_CMP_F64(op)  REGOP(op##_f64, R3, 0, none, RD(boolean), RU(f64), RU(f64))
#define REGOP_CMP_ANY(op)  REGOP(op##_any, R3, RF_THROWS, none, RD(boolean), RU(any), RU(any))
#define REGOP_CMP_ANYN(op) REGOP(op##_any, R3, 0, none, RD(boolean), RU(any), RU(any))
#define REGOP_JCMP_I32(op) REGOP(j##op##_i32, RRJ, RF_BRANCH, none, RU(i32), RU(i32), RNO)
#define REGOP_JCMP_F64(op) REGOP(j##op##_f64, RRJ, RF_BRANCH, none, RU(f64), RU(f64), RNO)
#define REGOP_MOV(t)       REGOP(mov_##t, R2, 0, none, RD(t), RU(t), RNO)
#define REGOP_GETF(t)      REGOP(getf_##t, RRK, RF_DEREF, field, RD(t), RU(ref), RNO)
#define REGOP_SETF(t)      REGOP(setf_##t, RRK, RF_SIDE | RF_DEREF, field, RU(ref), RU(t), RNO)
#define REGOP_GETARR(t)    REGOP(getarr_##t, R3, RF_THROWS | RF_DEREF, none, RD(t), RU(ref), RU(i32))
#define REGOP_SETARR(t)    REGOP(setarr_##t, R3, RF_THROWS | RF_SIDE | RF_DEREF, none, RU(ref), RU(i32), RU(t))
#define REGOP_BOX(t)       REGOP(box_##t, R2, 0, none, RD(any), RU(t), RNO)
#define REGOP_UNBOX(t)     REGOP(unbox_##t, R2, RF_THROWS, none, RD(t), RU(any), RNO)
#define REGOP_RET(t)       REGOP(ret_##t, R1, RF_TERM, none, RU(t), RNO, RNO)

/* ---- control ---- */
REGOP(nop,     N, 0, none, RNO, RNO, RNO)
REGOP(opx,     RK, RF_THROWS | RF_SIDE, value, RD(any), RNO, RNO) /* rare operation, sub-op in the constant */
REGOP(jmp,     J, RF_BRANCH | RF_TERM, none, RNO, RNO, RNO)
REGOP(settry,  RJ, RF_BRANCH, none, RD(any), RNO, RNO) /* push an exception handler: the exception goes to A, then jump */
REGOP(endtry,  N, 0, none, RNO, RNO, RNO)
REGOP(closeloc, RI, RF_SIDE, none, RU(any), RNO, RNO)  /* detach the closures of local variable imm (end of a scope) */              /* pop the innermost exception handler */
/* iteration: the iterator is in register A (for-of: A+1 holds its next method) */
REGOP(forof_start, R2, RF_THROWS | RF_SIDE, none, RD(any), RU(any), RNO)   /* A, A+1 = iterator and next of the iterable B */
REGOP(forof_next,  RRJ, RF_BRANCH | RF_THROWS | RF_SIDE, none, RD(any), RU(any), RNO) /* A = next value of the iterator B, B+1; jump when done */
REGOP(iterclose,   R1, RF_THROWS | RF_SIDE, none, RU(any), RNO, RNO)       /* close the iterator A unless it is finished */
REGOP(iterclose_throw, R2, RF_TERM | RF_THROWS | RF_SIDE, none, RU(any), RU(any), RNO) /* close the iterator A, then rethrow the exception B */
REGOP(forin_start, R2, RF_THROWS | RF_SIDE, none, RD(any), RU(any), RNO)
REGOP(forin_next,  RRJ, RF_BRANCH | RF_THROWS | RF_SIDE, none, RD(any), RU(any), RNO)
/* spread: the array is in register A and the next index, an int, in A+1 */
REGOP(arrpush,   R2, RF_THROWS | RF_SIDE, none, RU(any), RU(any), RNO)   /* A[A+1++] = B */
REGOP(arrappend, R2, RF_THROWS | RF_SIDE, none, RU(any), RU(any), RNO)   /* append the elements of the iterable B */
REGOP(applyfn,   RRI, RF_THROWS | RF_SIDE, none, RD(any), RU(any), RNO)   /* A = apply(B, B+1, B+2) with this B+1 (imm 1: new with new.target B+1) */
REGOP(jtrue_boolean,  RJ, RF_BRANCH, none, RU(boolean), RNO, RNO)
REGOP(jfalse_boolean, RJ, RF_BRANCH, none, RU(boolean), RNO, RNO)
REGOP(jtrue_any,      RJ, RF_BRANCH, none, RU(any), RNO, RNO)
REGOP(jfalse_any,     RJ, RF_BRANCH, none, RU(any), RNO, RNO)
REGOP(jnull_ref,      RJ, RF_BRANCH, none, RU(ref), RNO, RNO)
REGOP(jnotnull_ref,   RJ, RF_BRANCH, none, RU(ref), RNO, RNO)
REGOP_JCMP_I32(lt) REGOP_JCMP_I32(le) REGOP_JCMP_I32(gt) REGOP_JCMP_I32(ge)
REGOP_JCMP_I32(eq) REGOP_JCMP_I32(ne)
REGOP_JCMP_F64(lt) REGOP_JCMP_F64(le) REGOP_JCMP_F64(gt) REGOP_JCMP_F64(ge)
REGOP_JCMP_F64(eq) REGOP_JCMP_F64(ne)
/* jump when the comparison is false (differs from the inverse comparison for NaN) */
#define REGOP_JNCMP_F64(op) REGOP(jn##op##_f64, RRJ, RF_BRANCH, none, RU(f64), RU(f64), RNO)
REGOP_JNCMP_F64(lt) REGOP_JNCMP_F64(le) REGOP_JNCMP_F64(gt) REGOP_JNCMP_F64(ge)

REGOP(retvoid, N, RF_TERM, none, RNO, RNO, RNO)
REGOP_RET(any) REGOP_RET(i32) REGOP_RET(f64) REGOP_RET(boolean) REGOP_RET(ref)
REGOP(throw_any, R1, RF_TERM | RF_THROWS, none, RU(any), RNO, RNO)

/* ---- moves and constants ---- */
REGOP_MOV(i32) REGOP_MOV(f64) REGOP_MOV(boolean)
REGOP(mov_any,  R2, 0, none, RD(any), RU(any), RNO)  /* copy: retains */
REGOP(mov_ref,  R2, 0, none, RD(ref), RU(ref), RNO)
REGOP(take_any, R2, 0, none, RD(any), RT(any), RNO)  /* move: source left empty */
REGOP(take_ref, R2, 0, none, RD(ref), RT(ref), RNO)
REGOP(ldi_i32,     RI, 0, none, RD(i32), RNO, RNO)
REGOP(ldi_boolean, RI, 0, none, RD(boolean), RNO, RNO)
REGOP(ldk_f64, RK, 0, f64, RD(f64), RNO, RNO)
REGOP(ldk_i64, RK, 0, i64, RD(i64), RNO, RNO)
REGOP(ldk_any, RK, 0, value, RD(any), RNO, RNO)
REGOP(ld_undef,    R1, 0, none, RD(any), RNO, RNO)
REGOP(ld_uninit, R1, 0, none, RD(any), RNO, RNO) /* start of a let or const: reads throw until initialised */
REGOP(chkinit_any, RI, RF_THROWS, none, RU(any), RNO, RNO) /* ReferenceError if uninitialised, imm = local index */
REGOP(ld_uninit_i32, R1, 0, none, RD(i32), RNO, RNO)
REGOP(ld_uninit_f64, R1, 0, none, RD(f64), RNO, RNO)
REGOP(chkinit_i32, RI, RF_THROWS, none, RU(i32), RNO, RNO)
REGOP(chkinit_f64, RI, RF_THROWS, none, RU(f64), RNO, RNO)
REGOP(ld_null_any, R1, 0, none, RD(any), RNO, RNO)
REGOP(ld_null_ref, R1, 0, none, RD(ref), RNO, RNO)

/* ---- typed integer and float arithmetic ---- */
REGOP_INT_BIN(add) REGOP_INT_BIN(sub) REGOP_INT_BIN(mul)
REGOP_INT_BINT(div) REGOP_INT_BINT(mod)
REGOP_INT_BIN(band) REGOP_INT_BIN(bor) REGOP_INT_BIN(bxor)
REGOP_INT_BIN(shl) REGOP_INT_BIN(shr) REGOP_INT_BIN(ushr)
REGOP(neg_i32,  R2, 0, none, RD(i32), RU(i32), RNO)
REGOP(not_i32,  R2, 0, none, RD(i32), RU(i32), RNO)
REGOP(addi_i32, RRI, 0, none, RD(i32), RU(i32), RNO)
REGOP(inc_i32, R2, RF_THROWS, none, RD(i32), RU(i32), RNO) /* TypeError on overflow */
REGOP(dec_i32, R2, RF_THROWS, none, RD(i32), RU(i32), RNO)
REGOP_F64_BIN(add) REGOP_F64_BIN(sub) REGOP_F64_BIN(mul)
REGOP_F64_BIN(div) REGOP_F64_BIN(mod)
REGOP(neg_f64, R2, 0, none, RD(f64), RU(f64), RNO)
REGOP_CMP_I32(lt) REGOP_CMP_I32(le) REGOP_CMP_I32(gt) REGOP_CMP_I32(ge)
REGOP_CMP_I32(eq) REGOP_CMP_I32(ne)
REGOP_CMP_F64(lt) REGOP_CMP_F64(le) REGOP_CMP_F64(gt) REGOP_CMP_F64(ge)
REGOP_CMP_F64(eq) REGOP_CMP_F64(ne)
REGOP(lnot_boolean, R2, 0, none, RD(boolean), RU(boolean), RNO)

/* ---- generic JavaScript arithmetic ---- */
REGOP_ANY_BIN(add) REGOP_ANY_BIN(sub) REGOP_ANY_BIN(mul) REGOP_ANY_BIN(div)
REGOP_ANY_BIN(mod) REGOP_ANY_BIN(pow) REGOP_ANY_BIN(band) REGOP_ANY_BIN(bor)
REGOP_ANY_BIN(bxor) REGOP_ANY_BIN(shl) REGOP_ANY_BIN(sar) REGOP_ANY_BIN(shr)
REGOP_ANY_UN(neg) REGOP_ANY_UN(plus) REGOP_ANY_UN(bnot) REGOP_ANY_UN(inc)
REGOP_ANY_UN(dec)
REGOP(tostr_any, R2, RF_THROWS | RF_SIDE, none, RD(any), RU(any), RNO) /* ToString, for template substitutions */
/* class operations: the "window" ops address the stack-shaped registers below A */
REGOP(defclass_any,  RK, RF_THROWS | RF_SIDE, atom, RU(any), RNO, RNO) /* class definition on the window below A: parent, bytecode -> ctor, proto; payload high: flags | 256 if the name is computed */
REGOP(defmethod_any, RK, RF_THROWS | RF_SIDE, atom, RU(any), RNO, RNO) /* class method on the window below A: [key] function; payload high: flags | 256 if computed */
REGOP(chkctor,       N, RF_THROWS, none, RNO, RNO, RNO)       /* TypeError unless called with new */
REGOP(initctor_any,  R1, RF_THROWS | RF_SIDE, none, RD(any), RNO, RNO) /* A = result of calling the parent constructor with the arguments */
REGOP(getsuper_any,  R2, RF_THROWS, none, RD(any), RU(any), RNO)
REGOP(sethome_any,   R2, RF_SIDE, none, RU(any), RU(any), RNO)       /* home object B of method A */
REGOP(chkbrand_any,  R2, RF_THROWS, none, RU(any), RU(any), RNO)
REGOP(addbrand_any,  R2, RF_THROWS | RF_SIDE, none, RU(any), RU(any), RNO)
REGOP(getpriv_any,   R3, RF_THROWS, none, RD(any), RU(any), RU(any))
REGOP(putpriv_any,   R3, RF_THROWS | RF_SIDE, none, RU(any), RU(any), RU(any)) /* object A, value B, key C */
REGOP(defpriv_any,   R3, RF_THROWS | RF_SIDE, none, RU(any), RU(any), RU(any)) /* object A, key B, value C */
REGOP(getsuperval_any, R2, RF_THROWS, none, RD(any), RU(any), RNO) /* this, home prototype, key in B, B+1, B+2 */
REGOP(chkctorret_any, R2, RF_THROWS, none, RD(any), RU(any), RNO)  /* A = true when this must be returned */
REGOP(privsym_any,   RK, RF_THROWS, atom, RD(any), RNO, RNO)
REGOP(toobj_any, R2, RF_THROWS | RF_SIDE, none, RD(any), RU(any), RNO) /* ToObject */
REGOP(topkey_any, R2, RF_THROWS | RF_SIDE, none, RD(any), RU(any), RNO) /* ToPropertyKey */
REGOP(copyx_any, R3, RF_THROWS | RF_SIDE, none, RU(any), RU(any), RU(any)) /* copy the own enumerable properties of B to A except the keys of C */
REGOP(getcvchk_any, RI, RF_THROWS, none, RD(any), RNO, RNO) /* closure variable with a ReferenceError when uninitialised */
REGOP(setcvchk_any, RI, RF_THROWS | RF_SIDE, none, RU(any), RNO, RNO) /* store into an initialised closure variable */
REGOP(setcvinit_any, RI, RF_THROWS | RF_SIDE, none, RU(any), RNO, RNO) /* initialise a closure variable: error if already initialised */
REGOP(typeof_any, R2, 0, none, RD(any), RU(any), RNO)
REGOP(tobool_any, R2, 0, none, RD(boolean), RU(any), RNO)
REGOP(lnot_any,   R2, 0, none, RD(boolean), RU(any), RNO)
REGOP_CMP_ANY(lt) REGOP_CMP_ANY(le) REGOP_CMP_ANY(gt) REGOP_CMP_ANY(ge)
REGOP_CMP_ANY(eq) REGOP_CMP_ANY(ne)
REGOP_CMP_ANY(instanceof) REGOP_CMP_ANY(in)
REGOP_CMP_ANYN(seq) REGOP_CMP_ANYN(sne)

/* ---- conversions between typed registers and any ---- */
REGOP(i32_to_f64, R2, 0, none, RD(f64), RU(i32), RNO)
REGOP(f64_to_i32, R2, 0, none, RD(i32), RU(f64), RNO) /* ToInt32 */
REGOP_BOX(i32) REGOP_BOX(f64) REGOP_BOX(boolean)
REGOP(box_ref, R2, 0, none, RD(any), RU(ref), RNO)
REGOP_UNBOX(i32) REGOP_UNBOX(f64) REGOP_UNBOX(boolean)
REGOP(unbox_ref, RRK, RF_THROWS, cls, RD(ref), RU(any), RNO) /* checked class */

/* ---- objects and properties ---- */
REGOP(new_object, R1, RF_THROWS, none, RD(any), RNO, RNO)
REGOP(new_array,  R1, RF_THROWS, none, RD(any), RNO, RNO)
REGOP(new_inst,   RK, RF_THROWS, cls, RD(ref), RNO, RNO)
REGOP(closure,    RK, RF_THROWS, func, RD(any), RNO, RNO)
REGOP(getf_any, RRK, RF_THROWS | RF_IC, atom, RD(any), RU(any), RNO)
REGOP(setf_any, RRK, RF_THROWS | RF_IC | RF_SIDE, atom, RU(any), RU(any), RNO)
REGOP_GETF(i32) REGOP_GETF(f64) REGOP_GETF(boolean) REGOP_GETF(ref)
REGOP_SETF(i32) REGOP_SETF(f64) REGOP_SETF(boolean) REGOP_SETF(ref)
REGOP(getidx_any, R3, RF_THROWS, none, RD(any), RU(any), RU(any))
REGOP(tokey_any, R3, RF_THROWS, none, RD(any), RU(any), RU(any)) /* a = ToPropertyKey(b) of object c, for get_array_el3 */
REGOP(setidx_any, R3, RF_THROWS | RF_SIDE, none, RU(any), RU(any), RU(any))
REGOP_GETARR(i32) REGOP_GETARR(f64)
REGOP_SETARR(i32) REGOP_SETARR(f64)
/* Float64Array / Int32Array element access: the object is checked at run time, bounds failures throw a RangeError */
REGOP(chk_f64arr, R1, RF_THROWS, none, RU(any), RNO, RNO)
REGOP(chk_i32arr, R1, RF_THROWS, none, RU(any), RNO, RNO)
REGOP(chk_bool, R1, RF_THROWS, none, RU(any), RNO, RNO)
REGOP(chk_str, R1, RF_THROWS, none, RU(any), RNO, RNO)
REGOP(chk_obj, R1, RF_THROWS, none, RU(any), RNO, RNO)
REGOP(getel_f64, R3, RF_THROWS | RF_SIDE, none, RD(f64), RU(any), RU(i32))
REGOP(getel_i32, R3, RF_THROWS | RF_SIDE, none, RD(i32), RU(any), RU(i32))
REGOP(setel_f64, R3, RF_THROWS | RF_SIDE, none, RU(any), RU(i32), RU(f64))
REGOP(setel_i32, R3, RF_THROWS | RF_SIDE, none, RU(any), RU(i32), RU(i32))
REGOP(chkcoerce_any, R1, RF_THROWS | RF_SIDE, none, RU(any), RNO, RNO) /* TypeError for null and undefined (destructuring source) */
REGOP(defidx_any, R3, RF_THROWS | RF_SIDE, none, RU(any), RU(any), RU(any)) /* define an own data property with a computed key */
REGOP(copyrest_any, R3, RF_THROWS | RF_SIDE, none, RD(any), RU(any), RU(any)) /* A = new object with the own properties of B except those of C */
REGOP(defmeth_any, R3, RF_THROWS | RF_SIDE, none, RU(any), RU(any), RU(any)) /* object literal method: key B, function C of object A */
REGOP(defget_any, R3, RF_THROWS | RF_SIDE, none, RU(any), RU(any), RU(any)) /* object literal getter */
REGOP(defset_any, R3, RF_THROWS | RF_SIDE, none, RU(any), RU(any), RU(any)) /* object literal setter */
REGOP(setproto_any, R2, RF_THROWS | RF_SIDE, none, RU(any), RU(any), RNO) /* __proto__: B in an object literal A */
REGOP(copydata_any, R2, RF_THROWS | RF_SIDE, none, RU(any), RU(any), RNO) /* copy the own enumerable properties of B to A (object spread) */
REGOP(deff_any, RRK, RF_THROWS | RF_SIDE, atom, RU(any), RU(any), RNO) /* define an own data property */
REGOP(setname_any, RK, RF_THROWS | RF_SIDE, atom, RU(any), RNO, RNO) /* name an anonymous function */
REGOP(ldthis, R1, 0, none, RD(any), RNO, RNO)
REGOP(getcv_any, RI, 0, none, RD(any), RNO, RNO) /* closure variable, imm = index */
REGOP(setcv_any, RI, RF_SIDE, none, RU(any), RNO, RNO)
REGOP(regexp_any, R3, RF_THROWS, none, RD(any), RU(any), RU(any))
REGOP(delete_any, R3, RF_THROWS | RF_SIDE, none, RD(boolean), RU(any), RU(any))
REGOP(tonum_any, R2, RF_THROWS, none, RD(any), RU(any), RNO) /* ToNumeric */
REGOP(isundef_any, R2, 0, none, RD(boolean), RU(any), RNO)
REGOP(isnull_any, R2, 0, none, RD(boolean), RU(any), RNO)
REGOP(isundefnull_any, R2, 0, none, RD(boolean), RU(any), RNO)
REGOP(typeofundef_any, R2, 0, none, RD(boolean), RU(any), RNO) /* typeof x === "undefined" */
REGOP(typeoffunc_any, R2, 0, none, RD(boolean), RU(any), RNO) /* typeof x === "function" */
REGOP(rest_any, RI, RF_THROWS | RF_SIDE, none, RD(any), RNO, RNO) /* A = array of the arguments from index imm */
REGOP(special_any, RI, RF_THROWS, none, RD(any), RNO, RNO) /* arguments, this function, new.target, ... imm = kind */
REGOP(ldglobal, RK, RF_THROWS | RF_IC, atom, RD(any), RNO, RNO)
REGOP(ldglobal_undef, RK, RF_THROWS | RF_IC, atom, RD(any), RNO, RNO) /* typeof of an unresolved name gives undefined */
/* suspension (generators and async functions): the value register A goes to the driver mailbox */
REGOP(susp, RI, RF_SIDE, none, RU(any), RNO, RNO)       /* suspend; imm 0 await, 1 yield; resumes at the next instruction */
REGOP(ginit, N, RF_SIDE, none, RNO, RNO, RNO)           /* initial yield of a generator */
REGOP(recv_any, R1, RF_SIDE, none, RD(any), RNO, RNO)   /* A = value sent on resume */
REGOP(recv2_any, R2, RF_SIDE, none, RD(any), RD(any), RNO) /* A = value sent on resume, B = completion kind */
REGOP(retasync, R1, RF_TERM, none, RU(any), RNO, RNO)   /* return A from a generator or async function */
REGOP(throwerr, RK, RF_TERM | RF_THROWS, atom, RD(any), RNO, RNO) /* A is unused; throw the error of kind (payload high) about the atom */
REGOP(usingchk_any, RRI, RF_THROWS | RF_SIDE, none, RD(any), RU(any), RNO) /* A = disposal method of B for hint imm */
REGOP(delglobal, RK, RF_THROWS | RF_SIDE, atom, RD(any), RNO, RNO)
REGOP(stglobinit, RK, RF_THROWS | RF_IC | RF_SIDE, atom, RU(any), RNO, RNO) /* initialise a global lexical variable */
REGOP(chkuninit_any, RI, RF_THROWS, none, RU(any), RNO, RNO) /* ReferenceError if already initialised (this in a derived constructor), imm = local index */
REGOP(privin_any, R3, RF_THROWS, none, RD(any), RU(any), RU(any)) /* A = (private name C) in B */
REGOP(forawait_start, R2, RF_THROWS | RF_SIDE, none, RD(any), RU(any), RNO) /* A, A+1 = async iterator and next of B */
REGOP(forawait_next, R2, RF_THROWS | RF_SIDE, none, RD(any), RU(any), RNO)  /* A = call next B+1 on iterator B */
REGOP(iternext_any, R2, RF_THROWS | RF_SIDE, none, RD(any), RU(any), RNO)   /* A = next(A) of iterator B, next method B+1 */
REGOP(chkiterobj, R1, RF_THROWS, none, RU(any), RNO, RNO)                    /* TypeError unless A is an object */
REGOP(itercall_any, RRI, RF_THROWS | RF_SIDE, none, RD(any), RU(any), RNO)   /* A = B.throw/return(A), A+1 = method missing; imm bit0 throw, bit1 no argument */
REGOP(getvaldone_any, R2, RF_THROWS | RF_SIDE, none, RD(any), RU(any), RNO)  /* A = value of result A, A+1 = done; B (iterator) cleared when done */
REGOP(usingdisp_any, R2, RF_SIDE, none, RU(any), RU(any), RNO)   /* dispose B (method B+1), folding a failure into the error state A */
REGOP(usingdispa_any, R2, RF_THROWS | RF_SIDE, none, RD(any), RU(any), RNO) /* A = result of the async disposal of B (method B+1), undefined if nothing to do */
REGOP(usingmerge_any, R2, RF_SIDE, none, RD(any), RD(any), RNO)  /* A = error state A suppressed by the new error B */
REGOP(usingend_any, R1, RF_THROWS | RF_SIDE, none, RU(any), RNO, RNO) /* throw the error state A unless uninitialised */
REGOP(ldbig_any, RI, 0, none, RD(any), RNO, RNO)  /* A = short bigint of the immediate */
/* with: the atom is the payload low word, the high word is 1 when the unscopables are checked */
REGOP(withhas_any, RRK, RF_THROWS | RF_SIDE, atom, RD(boolean), RU(any), RNO) /* A = the object B has an accessible binding */
REGOP(withget_any, RRK, RF_THROWS | RF_SIDE, atom, RD(any), RU(any), RNO)     /* A = value of the binding of B */
REGOP(withput_any, RRK, RF_THROWS | RF_SIDE, atom, RU(any), RU(any), RNO)     /* store the value B in the binding of the object A */
REGOP(withdel_any, RRK, RF_THROWS | RF_SIDE, atom, RD(any), RU(any), RNO)     /* A = delete the binding of B */
REGOP(withref_any, RRK, RF_THROWS | RF_SIDE, atom, RD(any), RU(any), RNO)     /* A = value of the binding of B, undefined if gone */
/* references of sloppy code: A holds the object and A+1 the key */
REGOP(makeref_any, RK, RF_THROWS | RF_SIDE, atom, RD(any), RNO, RNO)   /* reference to a local, argument or closure variable (payload high: mode << 16 | index) */
REGOP(makegref_any, RK, RF_THROWS | RF_SIDE, atom, RD(any), RNO, RNO)  /* reference to a global variable */
REGOP(getrefv_any, R3, RF_THROWS | RF_SIDE, none, RD(any), RU(any), RU(any)) /* A = value of the reference (B, C) */
REGOP(putrefv_any, R3, RF_THROWS | RF_SIDE, none, RU(any), RU(any), RU(any)) /* store C in the reference (A, B) */
REGOP(evalcall_any, RI, RF_THROWS | RF_SIDE, none, RD(any), RNO, RNO)  /* direct eval: A = function, A+1.. = arguments; imm = argc | scope << 16 */
REGOP(evalapply_any, RI, RF_THROWS | RF_SIDE, none, RD(any), RNO, RNO) /* direct eval with an argument array: A = function, A+1 = array; imm = scope */
REGOP(setnamec_any, R2, RF_THROWS | RF_SIDE, none, RU(any), RU(any), RNO) /* set the name of function A from key B */
REGOP(import_any, R3, RF_THROWS, none, RD(any), RU(any), RU(any)) /* A = import(B, options C) */
REGOP(putsuperval_any, R1, RF_THROWS | RF_SIDE, none, RU(any), RNO, RNO) /* this, home prototype, key, value in A..A+3 */
REGOP(stglobal, RK, RF_THROWS | RF_IC | RF_SIDE, atom, RU(any), RNO, RNO)

/* ---- calls (callee, this and argument registers follow word 0) ---- */
REGOP(call,     CALL, RF_THROWS | RF_CALL | RF_SIDE, none, RD(any), RNO, RNO)
REGOP(callm,    CALL, RF_THROWS | RF_CALL | RF_SIDE, none, RD(any), RNO, RNO)
REGOP(callnewt, CALL, RF_THROWS | RF_CALL | RF_SIDE, none, RD(any), RNO, RNO) /* construct with an explicit new.target in the this register */
REGOP(callnew,  CALL, RF_THROWS | RF_CALL | RF_SIDE, none, RD(any), RNO, RNO)
REGOP(arrayfrom, CALL, RF_THROWS | RF_CALL, none, RD(any), RNO, RNO) /* array literal from the argument registers, the callee slot is unused */
REGOP(tailcall, CALL, RF_THROWS | RF_CALL | RF_SIDE | RF_TERM, none, RNO, RNO, RNO)
REGOP(calld,    CALL, RF_THROWS | RF_CALL | RF_SIDE, func, RD(any), RNO, RNO) /* direct, typed target */

/* family helpers are local to this list */
#undef REGOP_INT_BIN
#undef REGOP_INT_BINT
#undef REGOP_F64_BIN
#undef REGOP_ANY_BIN
#undef REGOP_ANY_UN
#undef REGOP_CMP_I32
#undef REGOP_CMP_F64
#undef REGOP_CMP_ANY
#undef REGOP_CMP_ANYN
#undef REGOP_JCMP_I32
#undef REGOP_JCMP_F64
#undef REGOP_JNCMP_F64
#undef REGOP_MOV
#undef REGOP_GETF
#undef REGOP_SETF
#undef REGOP_GETARR
#undef REGOP_SETARR
#undef REGOP_BOX
#undef REGOP_UNBOX
#undef REGOP_RET
