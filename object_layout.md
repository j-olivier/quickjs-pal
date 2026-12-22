# Typed objects, classes and arrays (design note)

Status: proposal. It refines sections 4, 7 and 8 of `type_model.md` for what
the engine can do next, given what already exists on the `type_experiment`
branch. Read `type_model.md` first.

**Superseded in part by `ts_compliance.md`** (decision: full TypeScript
compliance, speed-ups optional). Read these sections of this note with the
following corrections, which win over the text below:

- Sealed classes (section 3) are an **opt-in layout**, not the meaning of
  `class`. A class is structural for the checker; `check_class` and the unchecked
  `getf_cls`/`setf_cls` apply only to classes declared or proven sealed.
- Fields have **no zero default** (3.4): they are `undefined` until assigned, and
  `strictPropertyInitialization` is the definite assignment rule. Optional fields
  are `T | undefined`.
- The boundary checks and the exotic write hook (3.3, 4) belong to **sound
  mode**, which is opt in. Outside it, a typed annotation never makes a valid
  TypeScript program throw.
- `T[]` is a real `Array` (5). The `TypedList` of section 5.2 is the engine
  extension for `f64[]`/`i32[]`, and `number[]` gets element kind speculation
  instead (`ts_compliance.md` section 4).
- Open questions 1, 2 and 4 are answered: `Array` compatible, no zero defaults,
  `undefined` for absent optional fields.
- New composite operations are register ops emitted by direct emission only
  (section 7 here, `ts_compliance.md` section 5.2).

## 1. Where we are

Checked today, in `"use types"` code:

- `i32`, `f64`, `Float64Array`, `Int32Array` (specialised opcodes, typed
  registers in the register VM).
- `boolean`, `string`, `object` (any non null object): run time check only, one
  `check_type <JSStaticType>` opcode on the stack VM, `chk_*` on the register VM.
- Call sites of typed function declarations are checked at compile time when
  the argument types are known (`tp_arg_mismatch`).

Accepted and **ignored** (the type is `NONE`, untyped): `T[]`, object types
`{ x: i32 }`, `interface` (erased), generics, unions, tuples, function types.
`class` has no field types.

Engine facts the design relies on:

- Every value is a NaN-boxed `JSValue`. A raw `f64` is already a valid
  `JSValue`, and an `i32` is an int-tagged one. So a typed field or element
  needs **no different storage format** for numbers: only the type invariant has
  to be enforced.
- An object is `JSObject { shape, prop[] }`. A shape maps property names to
  slot indexes, is shared between objects, and is immutable once hashed. The
  register VM `getf`/`setf` inline caches key on `shape` and skip exotic objects
  (`is_exotic`).
- `JSClassExoticMethods` lets a class intercept `define_own_property`,
  `set_property`, `delete_property`, `get_own_property_names`, and so on. Only
  objects of that class pay for it.
- `JSObject` has no free flag bit (the flag byte is full). A new per-object
  field needs a new member or a class id (`class_id` is 16 bits).

## 2. Decision summary

| construct            | kind of check                    | representation                         |
|----------------------|----------------------------------|----------------------------------------|
| `class C { x: f64 }` | **nominal, sealed**              | real `JSObject`, fixed shape, JSValue slots |
| `interface` / `{x: T}` | **structural, checked per use** | any object; names checked, field reads unboxed with a check |
| `T[]` (`f64[]`, `i32[]`, `C[]`) | **nominal container** | new class `TypedList<T>`, raw buffer + length, *not* `Array` |
| `Float64Array` etc.  | nominal (done)                   | existing typed arrays                  |

The two rules that make this memory safe:

1. **Unchecked offsets only on sealed shapes.** Typed code may read slot `k`
   of an object without a name lookup only if the object's shape is the class
   shape (or a derived class shape that extends it), and that shape cannot
   change.
2. **Untyped code can never break a typed invariant.** Every way untyped code
   can write a typed field or element (assignment, `defineProperty`,
   `Object.assign`, `Reflect.set`, `Array.prototype.push`, ...) either goes
   through a checked path or is impossible for that object.

## 3. Typed classes (sealed layout)

### 3.1 Representation

A typed class compiles to an ordinary QuickJS class (constructor, prototype,
methods) plus a **class descriptor** `JSTypedClass`:

```
JSTypedClass {
    JSAtom   name;
    JSTypedClass *base;         // single inheritance
    uint16_t depth;             // 0 for a root class
    JSTypedClass *display[depth + 1]; // Cohen display: O(1) subclass test
    JSShape *shape;             // sealed shape: all fields in declaration order
    uint16_t nfields;
    struct { JSAtom name; JSStaticType type; JSTypedClass *cls; uint16_t slot; } field[];
}
```

- Field slots are `prop[slot]`, in the order of the layout. The base fields come
  first with the same slots, so a derived shape is an extension of the base
  shape and `slot` of a base field is valid on a derived object.
- The shape is created once at class definition, with all fields as writable,
  enumerable, **non-configurable** data properties, and the object is created
  non-extensible. Because of that nothing can add, delete or reconfigure a field
  (`Object.defineProperty`, `delete` and `Object.setPrototypeOf` fail with the
  normal TypeError). This part needs no exotic hook.
- The instance keeps `class_id = JS_CLASS_OBJECT`. The descriptor is found from
  the shape (`shape->typed_class`, one pointer added to `JSShape`), so no
  `JSObject` growth.

### 3.2 Typed access

New stack opcodes and register ops (`getf_cls`, `setf_cls`; operand = slot, the
class comes from a per-function class table indexed by the register type):

```
getf_cls  dst, obj, slot     // obj : ref<C>, known non null
setf_cls  obj, slot, src     // src : the declared field type, already checked
```

- `obj` is `ref<C>` by its register type. The typed boundary already guarantees
  it (3.4), so **no per-access shape check** is needed for values that came from
  typed code. The verifier checks `slot < C.nfields` and the field type against
  the operand register type.
- A value of declared type `C` that arrives from `any` goes through
  `check_class C`: `obj->shape->typed_class->display[C.depth] == C`, one load and
  one compare.
- Field types: `i32`, `f64`, `boolean`, `string` and `object` use the existing
  checks. A field of class type `D` or `D | null` is `ref<D>` / `ref<D>?`.
  Reading a number field gives a typed register with no check, because every
  writer checked it (3.3).

### 3.3 Who can write a field

| writer                              | how it stays sound |
|-------------------------------------|--------------------|
| typed code (`setf_cls`)             | the compiler checked the static type; verifier rechecks the register type |
| untyped `o.x = v`, `o["x"] = v`     | the generic set path writes the slot directly, so it **must** check |
| `Object.assign`, `Reflect.set`, spread targets, destructuring defaults | same generic path |
| `Object.defineProperty(o, 'x', {value})` | rejected: non-configurable, and the value must pass the field check |

The generic write path therefore needs a check, and the cheapest way that does
not slow down ordinary objects is an **exotic class for typed instances**:

- Give typed instances a hidden class id `JS_CLASS_TYPED_OBJECT` with
  `exotic = { set_property, define_own_property }` only. Both validate the
  declared field type, then store. Everything else (reads, `in`, enumeration)
  uses the default path.
- Objects of this class have `is_exotic = 1`, so the existing `getf`/`setf`
  inline caches and fast paths already skip them for untyped code. Typed code
  uses `getf_cls`/`setf_cls`, which do not use the cache.
- `instanceof C` and `Object.getPrototypeOf` keep working (real prototype).

Cost: untyped property writes to typed instances are slower. That is the
accepted price of the boundary rule in `type_model.md` section 7.

### 3.4 Construction and `this`

- `new C(...)` allocates the object from `C.shape` with every slot set to the
  zero value of its type (`0`, `0.0`, `false`, `""`, `null`).
- A field of non nullable class type has **no** zero value. The checker requires
  a definite assignment in the constructor before the first use of `this` as a
  value (method call, passing, storing). Until then the slot holds `undefined`.
- Safety net, kept in v1: `getf_cls` of a non nullable reference field
  does a tag check (`undefined` throws). It costs one compare, removable later when
  the verifier proves definite assignment. This keeps the guarantee independent
  of the checker (the checker is not in the trusted base, `type_model.md` 9).
- Derived classes: `super(...)` runs the base constructor first. The base
  fields are assigned before the derived part is visible.

### 3.5 Methods

- A typed method is a normal function whose `this` has register type `ref<C>`.
- Direct calls: when the target is statically known (a `final` class or a
  method no subclass overrides in the module) emit `call_direct`, as already done
  for typed global functions. Otherwise use the prototype lookup with the existing
  inline cache (keyed on `shape`, which is unique per class, so the cache is
  monomorphic per class).
- A method entry from untyped code is the usual boundary stub: check `this`
  with `check_class`, check and unbox the arguments, then run the typed body.

## 4. Interfaces and object types

`interface P { x: i32; y?: f64 }` and `{ x: i32 }` are **structural** and
describe objects that may be plain, mutable and shared with untyped code. Only
names and types are checked, and soundness cannot rely on a shape that can
change.

Rules:

- **Static**: inside typed code the checker verifies that `p.x` exists in the
  interface, that assignments have the right type, and that structural
  compatibility holds between interfaces and classes. No opcode involved.
- **Boundary** (`check_iface I`): at a typed parameter, `as I` or an annotated
  `let`, check that the value is a non null object and that every required
  property exists with an acceptable value. This is O(fields), so cache the
  result per check site as `(shape -> ok)`; the cache is valid only for the
  presence and the name, **not** for the value types of plain objects.
- **Reads**: `p.x` on an interface typed value is `getf_any` followed by the
  existing unbox check for the field type. The check is repeated at each read
  because another alias may have changed the value. A sealed class instance
  passed as an interface is the exception, since then the shape proves the types
  (`shape->typed_class != NULL` makes the checked read free).
- **Writes** through an interface typed reference do the type check before the
  store, like any typed store.

Result: interfaces cost a check per read on plain objects (the price of
structural typing over mutable JS objects), and classes are the fast path.
Programs that want speed use classes, which matches the "typed classes remain
real objects" decision.

## 5. Arrays: `T[]`

### 5.1 Why not typed plain arrays

Making `JS_CLASS_ARRAY` typed (an element type flag on the object) was
considered and rejected as the first step. `Array` has many write paths that
store a `JSValue` without going through one function: fast array append,
`Array.prototype.push/splice/fill/copyWithin/sort/reverse`, `Array.from`,
`length` growth with holes, `Object.defineProperty` on an index, iterator
helpers, `structuredClone`-like copies. Each one would need an element check, and
the audit is easy to get wrong, which is exactly the class of bug this fork is
meant to remove. There is also no free flag bit in `JSObject`.

### 5.2 `TypedList<T>` class

A new built-in class, created by typed code and by `TypedList.from(...)`:

```
JSTypedList { uint32_t length, capacity; uint8_t elem; void *data; }
// elem: i32 | f64 | bool | ref (any refcounted JSValue, class checked per element type)
```

- `i32[]` stores `int32_t`, `f64[]` stores `double`; `bool[]` bytes; `C[]` and
  `string[]` store `JSValue` (counted).
- Element access `getel_list` / `setel_list` take a list register and an `i32`
  index, bounds checked inside the instruction (RangeError), like the typed array
  ops that exist now. The register VM versions are `getel_f64` style with the
  element kind in the opcode.
- `length` is a typed `i32` read of the header (this is the typed `.length`
  discussed before, and it needs no extra opcode: `getlen_list`).
- Methods (`push`, `pop`, `slice`, `map`, iteration, `indexOf`, `fill`, ...) are
  native functions on `TypedList.prototype` that check the argument type once.
  Because the data is private to the class, **no other code can store into it**
  (rule 2 of section 2 holds by construction).
- Untyped access: `list[i]` through an exotic `get_own_property`/`set_property`
  (index keys), which converts or throws on a wrong element type, exactly like
  typed arrays do now. `Array.isArray(list)` is `false` and `list instanceof
  Array` is `false` in v1 (see open questions).
- Literals: `const a: f64[] = [1, 2.5]` in typed code allocates a `TypedList`
  directly. An array literal of unknown element type stays a plain `Array`.
- Conversion: `Array.from(list)` and `TypedList.from(array)` copy; the second one
  validates each element.

Relation to `Float64Array`/`Int32Array`: those stay as the fixed length,
`ArrayBuffer` backed, interoperable types. `f64[]` is the growable, owned
sequence typed code asks for when it writes `f64[]`.

### 5.3 Fixed size arrays and slices

`f64[4]` (fixed size, inline) and `str`/slice views come after `TypedList`, they
reuse its element ops (`type_model.md` section 8).

## 6. How the type system names these

`JSStaticType` is a `uint8_t` enum used for registers and signatures, now 4 bits
in packed signatures. Composite types need an index, so:

- Keep the small enum for scalars and builtin kinds.
- Add `JS_TYPE_CLASS`, `JS_TYPE_IFACE`, `JS_TYPE_LIST` as *kinds*, plus a
  per-function **type table** (`JSTypeDesc[]` in the bytecode constants) giving
  the class descriptor, interface descriptor or list element type. A register or
  signature entry becomes `kind | index` (a `uint16_t`).
- The verifier validates the table (class slots in range, element kinds
  valid, no cycles in structural types) at load time. The same table is what
  bytecode serialization writes, so a loaded program is rechecked.
- Packed signatures move to a small interned signature table (the 64 bit packed
  form is already at its limit for 8 arguments of 4 bits).

## 7. Opcode budget

The stack VM opcode space is almost full (256 slots). The typed stack opcodes are a
migration aid, not the destination. Rule: new composite type operations are
added **only to the register VM** (16 bit opcodes, no pressure), and the stack
VM sees them through one generic `check_type`-like opcode or not at all.
In practice this means classes and `TypedList` are reachable only when running
with the register VM, which is also where direct IR emission is heading. The
type pass for composite types runs on the register IR (`regtype`), not on the
stack bytecode (`types.cpp`).

## 8. Interaction with other features

- **Generics**: `Array<T>` / `T[]` with a typed `T` maps to `TypedList<T>`
  (monomorphised by element kind: i32, f64, bool, ref). Generic functions over
  `T` are erased in v1 (shared instance, `any` elements).
- **Ownership** (`type_model.md` 5): `TypedList<C>` and class reference fields
  hold counts. `&T` parameters and `weak` fields are an independent step.
- **Bytecode serialization**: the type table and class descriptors are part of
  the function constants and the module header; classes are re-created from
  descriptors on load (shape built from the field list, never read as a raw
  pointer).
- **Fuzzing**: the descriptor reader and the type verifier get their own fuzz
  target next to `fuzz-regverify`.

## 9. Implementation order

Each step is independently shippable, tested and committed.

1. **Type table and verifier** for composite types in the register VM, no new
   language feature yet. Signatures through an interned table.
2. **Typed classes**: `class C { x: f64 }` parsing, descriptor, sealed shape,
   exotic write hook, `check_class`, `getf_cls`/`setf_cls`, constructors with
   definite assignment, field defaults. Tests: soundness from untyped code
   (assign wrong type, defineProperty, delete, Object.assign, setPrototypeOf).
3. **Typed methods and direct calls**, inheritance prefix rule, `check_class`
   against subclasses, boundary stubs.
4. **`TypedList<T>`**: class, element ops, `length`, literals, core methods,
   `for...of`, conversions. Tests mirror the typed array tests, plus every
   mutating method with a wrong element type.
5. **Interfaces and object types** as checked boundary types (`check_iface`).
6. **Typed `.length` / method calls on typed arrays** through the same class ops.
7. Direct emission of register IR from the parser for typed functions
   (replaces the stack intermediate for them).

## 10. Open questions

1. Should `T[]` be an `Array` subclass for `Array.isArray` and JSON, or stay a
   separate class with explicit conversions? (Separate is safe, subclass
   compatibility is friendlier for TypeScript sources.)
2. Zero initialised fields versus requiring an initializer for every field.
   Zero values hide bugs, but C-like code expects them.
3. Where the shape to class link lives: `JSShape` gets one pointer, or a side
   table keyed by shape. The first is faster and costs 8 bytes per shape.
4. Optional fields (`y?: f64`): modelled as `f64 | null` in classes (a boxed
   `JSValue` slot, null allowed), absent properties are only legal in interfaces.
5. Method overriding checks and `final` inference across modules.
6. Whether `getf_cls` may skip the shape proof for values coming from `any`
   without a prior `check_class` in the same function (verifier flow analysis),
   or always require the dominating check.
