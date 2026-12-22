# Type model (design note)

Status: proposal, nothing implemented. Branch `type_experiment`.
Companion to `register_vm_format.md`: this note is the contract between the
typed front end and the register VM. The VM only needs the parts marked **[VM]**.

**Superseded in part by `ts_compliance.md`.** The project must be fully
TypeScript compliant, with `i32`/`f64` as optional speed-ups. Corrections that
win over the text below: `undefined` exists and `T?` is `T | undefined` (section
2); classes are structural, nominal only through `private`/`protected`/`#x`, and
sealed layout is opt in (section 4); fields have no zero default (section 4);
`as T` is **erased**, never a checked cast (sections 7, 11); boundary checks are
an opt in sound mode (section 7); `T[]` is a real `Array` (sections 2, 8);
"full TypeScript compatibility" is no longer a non-goal (section 1), though the
exotic type features (conditional and mapped types) are checked leniently.

## 1. Goals and non-goals

Goals
- A TypeScript-compatible surface with C/C++-like declarations
  (`let x: i32`, `i32 x`), typed code that runs without per-operation tag checks.
- Deterministic memory management: reference counting by default, with
  compile-time borrow analysis removing counts where it can prove safety.
- Memory safety of typed code by construction: the verifier plus the boundary
  rules in section 7 mean typed code cannot observe a wrongly typed value.
- Untyped JavaScript keeps working unchanged. Typing is opt-in per file or
  function (`"use types"`), and the typed and untyped worlds call each other.

Non-goals (for now)
- A full Rust borrow checker with lifetime parameters.
- Full TypeScript type-system compatibility (conditional types, mapped types,
  declaration merging). We accept a checked subset and treat the rest as `any`.
- Soundness of untyped code. `any` stays dynamic.

## 2. Type universe

| kind        | examples                                | register repr **[VM]**        | refcounted |
|-------------|-----------------------------------------|-------------------------------|------------|
| integers    | `i8 i16 i32 u8 u16 u32`                 | raw int in an 8-byte slot     | no         |
| wide ints   | `i64 u64`                               | raw 64-bit in the slot        | no         |
| floats      | `f32 f64` (`number` = `f64`)            | raw double (`f32` widened)    | no         |
| bool        | `bool`                                  | raw 0/1                       | no         |
| any         | `any`                                   | NaN-boxed `JSValue`           | yes (tag)  |
| string      | `string`, slice view `str`              | `ref` to `JSString`; `str` = (ptr,len) pair of slots | yes / no |
| class       | `class Point {x: f64; y: f64}`          | `ref<Point>`                  | yes        |
| array       | `T[]`, `readonly T[]`                   | `ref<Array<T>>`               | yes        |
| typed array | `Float64Array`, `Uint8Array`            | `ref` to buffer view          | yes        |
| tuple       | `[i32, f64]`                            | flat slots or `ref` (sized)   | by content |
| function    | `(a: i32) => f64`                       | `ref<Closure>`                | yes        |
| optional    | `T?` / `T \| null`                      | same slot, null = 0 pointer   | as `T`     |
| union       | `A \| B`                                | tagged: `any` unless closed   | yes        |
| void/never  | `void`, `never`                         | no register                   | no         |

Notes
- `number` is `f64`, as in TypeScript. `i32` is a distinct typed integer. The
  existing "use types" prototype already infers `i32` and `f64`; this note
  keeps those semantics.
- `i64`/`u64` do not fit a NaN-boxed double, so they live only in typed
  registers and are boxed as `BigInt` when they cross into `any`.
- `undefined` does not exist in typed code. Absence is `T?` with `null`.
  Reading a missing field of an untyped object at a typed boundary is an
  error, not `undefined` (section 7).

## 3. Numeric semantics (must be fixed before opcodes)

- Integer arithmetic wraps (two's complement) at the declared width.
  Overflow never traps, so typed arithmetic is branch-free and matches the
  JavaScript `|0` idiom.
- Integer division by zero throws `RangeError` (no UB). `i32.MIN / -1` wraps.
- Shifts mask the count to the width (as JS `<<` does for 32 bits).
- Mixed `i32` + `f64` converts the integer to `f64` implicitly (widening only).
  Narrowing (`f64` to `i32`, `i64` to `i32`) is always explicit: `x as i32`
  (JS `ToInt32` truncation) or `i32.checked(x)` (throws on loss).
- `f32` arithmetic rounds to `f32` after each operation.
- Comparison of `f64` follows IEEE (NaN unordered); the fused compare+branch
  opcodes preserve that for both branch senses.

## 4. Classes and objects

- Typed classes are **nominal** in typed mode. Two classes with equal fields
  are different types. Structural compatibility is only available through
  `interface` types, which are checked at the call boundary (section 7).
- A class with declared field types has a fixed layout: fields live in flat
  slots at compile-time offsets, in a shape fixed at class definition. No
  adding/deleting properties and no prototype reassignment on sealed
  (typed) instances. This gives `getf`/`setf` a constant offset with no
  inline cache lookup.
- Methods are resolved through the class's method table (vtable for
  overridable methods, direct call for `final`/non-overridden). `this` is
  `ref<C>` and is non-null.
- Typed classes remain real QuickJS objects (shape, class id, prototype), so
  they can be passed to untyped code, stored in `any` and used with
  `instanceof`. Untyped code that mutates a sealed instance throws
  `TypeError`.
- Field defaults are required (typed code never observes an uninitialized
  field). Constructors must definitely assign every field; the checker
  verifies this.
- Inheritance is single (class), plus interfaces. Field offsets of a base are
  a prefix of the derived layout, so `ref<Base>` is valid for a derived value.

## 5. Ownership and lifetimes

Baseline: automatic reference counting, same as the engine today (`DupValue` /
`FreeValue`), made explicit in the IR.

Three reference kinds, declared by syntax, defaulted by the checker:

| kind     | syntax            | meaning                                         | cost |
|----------|-------------------|-------------------------------------------------|------|
| owned    | `T` (default)     | holds one count; released at scope end / move   | RC   |
| borrowed | `&T` (parameters) | no count; callee must not store or return it    | none |
| weak     | `weak T`          | no count; reads yield `T?`; cleared on release  | small |

Rules (checked by the compiler, not by the VM)
1. **Move on last use.** If an owned local is read for the last time by an
   assignment, argument pass or return, the compiler emits a move, not a
   retain plus a later release.
2. **Borrow elision.** A parameter declared `&T`, or inferred non-escaping, is
   passed without retain/release. A borrowed value cannot be stored in a field,
   captured by an escaping closure, returned, or assigned to an owned local
   without an explicit clone.
3. **Cycles.** There is no cycle collector in typed mode. Cycles are broken
   with `weak` fields (parent pointers, observers). Untyped code keeps the
   existing cycle collection, since it can create cycles freely.
4. **No full borrow checker in v1.** Aliasing XOR mutability is not enforced.
   Memory safety comes from refcounts and bounds checks, not from exclusivity.
   A future `&mut T` can add exclusivity as a compile-time check without a VM
   change, because borrowed references are already uncounted.

**[VM]** consequence: each register is either counted or not (the `ref_mask`
in the format note). `&T` registers are uncounted `ref`; the verifier only has
to check that an uncounted register is never stored to a counted location,
which is a per-opcode type rule, not an escape analysis.

## 6. Generics and unions

- Generics are **monomorphized** at compile time for typed instantiations
  (`Array<i32>` is a different layout from `Array<f64>`; no boxing). Generic
  code instantiated with `any` shares one generic instance.
- Instantiation limit and a per-module instance budget keep code size bounded.
- Unions: `A | B` of reference types compiles to a tagged check at use
  (narrowing via `typeof`/`instanceof`/discriminant field). A union containing
  a primitive and a reference is represented as `any`. Closed discriminated
  unions (`kind: "circle" | "square"`) become a tag field plus per-variant
  narrowing; this maps to Rust-style enums later.

## 7. The typed/untyped boundary (soundness rule)

Typed code never sees a wrongly typed value because every crossing is checked.

- **Untyped to typed call**: a typed function exposes a generated entry that
  checks and unboxes each argument (`i32`: int tag in range, `f64`: number,
  `ref<C>`: class id or subclass, `T?`: null or `ref<C>`). A failed check
  throws `TypeError` before the typed body runs. Inside the body, no check is
  repeated.
- **Typed to untyped call**: arguments are boxed (`box`, cannot fail). The
  result is `any`, and assigning it to a typed variable needs `as T` (a checked
  `unbox`) or a declared return type that the checker validates at the call.
- **Reading properties of untyped objects**: result is `any`; same rule.
- **Writing a typed field from untyped code**: the sealed-class setter
  validates the value against the declared field type.
- **Arrays**: `T[]` of a primitive stores raw elements. An untyped store into
  it converts or throws; an `any[]` is never viewed as `i32[]` without a copy
  or a full element check.
- `as unknown as T` is an escape hatch that still performs the runtime check.
  There is no unchecked cast in safe code. An `unsafe` block (later) is the
  only place for unchecked pointer or buffer access.

## 8. Strings, slices, buffers

- `string` is the existing refcounted `JSString`. `str` is a borrowed view
  `(ptr, len)` into one (or into a buffer), never nul-terminated, never owning.
  This matches the `CString` direction already used in the C++ runtime.
- Slices `T[]` views over arrays or typed arrays carry `(base ref, offset,
  len)`; every indexed access is bounds-checked by the opcode (`getidx`,
  `setidx`), with the length read from the slice, so a buffer overflow is not
  expressible.
- Typed-array element access is by element type (`getarr.f64`), with the
  bounds check inside the instruction.

## 9. Compilation pipeline

1. Lexer and parser build an AST that accepts both `let x: T` and `T x`.
2. Scope pass resolves names (replaces the stack-based resolver).
3. Type pass: check annotations, infer local types from initializers, check
   assignments, calls, overrides, definite assignment. Inference is local and
   forward only (no whole-program inference). Anything it cannot type is `any`.
4. Ownership pass: compute last uses, mark moves, borrows and escapes.
5. Lowering to a typed register IR, with explicit `retain` / `release` / `move`.
6. Emit the verifiable bytecode (see the format note); the verifier rechecks
   register types, so a checker bug cannot cause memory unsafety.

The checker is a compiler component, not part of the trusted base: the
verifier plus runtime checks are. This is why registers carry declared types
instead of relying on the checker's output being right.

## 10. What the VM requires from this model

1. A closed set of register types: `i32 u32 i64 u64 f32 f64 bool any ref
   ref-borrowed`, a signature per opcode, and per-register declared types in the
   function header.
2. Class layout descriptors (field offsets, field types, base prefix rule) in
   the constant pool, checked by the verifier when it validates `getf`/`setf`.
3. A boundary entry per typed function (checked unbox of arguments), generated
   by the compiler, so the VM has no separate "typed call" mode.
4. `box`/`unbox` (and `unbox` throwing `TypeError`) as the only conversion
   between typed and `any` registers.
5. Per-function `ref_mask` and handler table, as in the format note.

## 11. Open questions

1. **Integer literal and `number` defaults.** Does `let x = 1` infer `i32` or
   `f64`? TypeScript says `number` (`f64`); performance wants `i32`. Proposal:
   `f64` unless annotated, except loop counters proven to stay in range.
2. **Wrap vs trap on integer overflow** in typed code (section 3 picks wrap;
   a checked mode could be a build option).
3. **Closures capturing owned values**: capture by move vs by shared cell.
   Affects the closure representation and generator frames.
4. **Interface dispatch**: vtable per interface, or inline-cached lookup by
   name for interface-typed calls.
5. **Exceptions and ownership**: unwinding must release owned registers; the
   handler table and `ref_mask` cover this, but `weak` clearing order needs a
   rule.
6. **Declaration files**: do we consume `.d.ts` for host/native bindings, or a
   smaller native-binding syntax generated from the C++ side?
7. **Async and generators** with owned/borrowed values across suspension:
   borrowed references must not live across a suspend point (checker rule).
8. **Syntax**: how far the C-like form (`i32 x`) goes (function signatures,
   casts), and its parsing cost (needs a symbol-table lookup during parsing).

## 12. Suggested order

1. Freeze sections 2, 3 and 7 (types, numeric semantics, boundary rule). They
   are what the opcode table's register-type signatures depend on.
2. Build the VM's untyped half (opcode table, IR, verifier, serializer, `any`
   interpreter) against the format note.
3. Add typed locals and parameters (`i32`, `f64`, `bool`) and the boundary
   entries: smallest end-to-end typed slice.
4. Add typed classes and fields (section 4), then arrays and slices (8).
5. Add ownership annotations and borrow elision (5) once there is a benchmark
   showing refcount traffic is worth removing.
