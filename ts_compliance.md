# TypeScript compliance and direct register emission (design note)

Status: decisions taken, partly implemented. Branch `type_experiment`.
This note **overrides** `type_model.md` and `object_layout.md` wherever they
disagree with it. Those two notes keep the VM level machinery (type table,
descriptors, verifier rules); this one fixes the language level semantics.

## 1. Principle

The project must accept and correctly run **any valid TypeScript program**
(after type erasure, the program is ECMAScript and behaves as ECMAScript says).
Typing never changes the meaning of a valid program. Everything specific to this
engine is an **optional speed-up or an optional extra check**, enabled by an
explicit opt in, and removing the annotations or the opt in gives the same
observable behaviour.

Consequences:

1. Types are erased. A type annotation, `as`, `satisfies`, `!`, generics,
   interfaces, `declare`, `enum` (as TypeScript lowers it) have exactly the
   TypeScript run time meaning.
2. The static checker may reject programs that tsc rejects. It must **never
   reject a program tsc accepts**, except for the engine specific names in
   section 3, and those have a declaration shim.
3. Specialised code (`i32`/`f64` registers, typed arrays, sealed layouts,
   unchecked offsets) is only generated when it is **provably equivalent** to the
   generic code, or guarded by a check that falls back to the generic code.
4. Safety does not depend on the checker. The verifier and the run time checks
   are the trusted base, as in `type_model.md` section 9.

## 2. Decisions

| topic | decision |
|-------|----------|
| `number` | `f64`. `let x = 1` is `number`. Integer speed comes from range inference and guards, never from changing semantics. |
| `i32`, `f64`, `bool` | Engine names. They are refinements of `number` / `boolean`. A shipped `engine.d.ts` declares `type i32 = number`, `type f64 = number`, `type bool = boolean`, so tsc accepts our sources. |
| `undefined` | Exists. `x?: T` is `T \| undefined`. Absent properties read as `undefined`. |
| classes | **Structural** for the checker, as in TypeScript. Only `private`, `protected` and `#x` members make a class nominal. Instances are ordinary extensible objects. |
| sealed layout | Opt in (`sealed class C` or a per class directive), or inferred when escape analysis proves nothing can add a property. Never changes a valid program, because a program that adds a property to a sealed instance is rejected at compile time or the class is not sealed. |
| fields | Follow `strictPropertyInitialization`. No zero default. A field is `undefined` until assigned. |
| `T[]`, `Array<T>` | A real `Array`. `Array.isArray`, `JSON.stringify`, `concat`, spread, `sort` all work. Speed comes from element kind speculation (section 4). |
| `f64[]`, `i32[]` | Engine extension: an explicit packed list (`TypedList`), documented as not an `Array`. Not produced from `number[]`. |
| `as T` | Erased. Except `as i32` / `as f64`, which are numeric conversions in "use types" code and are documented as an engine extension. |
| checked cast | Separate spelling, e.g. `x as! T` or `T.check(x)`. Opt in. |
| boundary checks (`check_type`) | **Sound mode**, opt in per function or file. Off by default: a tsc clean program must not throw a `TypeError` that plain JavaScript would not. When on, they throw where TypeScript would have run unsoundly. |
| `enum` | TypeScript lowering: numeric members get a reverse mapping, `const enum` is inlined or lowered, string members have no reverse mapping. |
| `"use types"` | Selects the engine extensions (numeric conversion `as`, packed lists, sealed classes, sound mode). It does not change the meaning of plain TypeScript code. |

## 3. Names that tsc does not know

`i32`, `f64`, `bool`, `Float64Array`-as-annotation (known to tsc), packed lists
`f64[]` (tsc reads it as `number[]`, which is a harmless over approximation).
`engine.d.ts` aliases them, so a project type checks under tsc with no errors.
Where our checker is stricter than tsc (a call passing `f64` to an `i32`
parameter) the diagnostic is reported as an engine diagnostic, and the check is
skipped in a compliance mode that mirrors tsc exactly.

## 4. Speed without changing semantics

The fast paths are guarded, with a generic fallback, in this order of value:

1. **Numeric locals.** An `i32` or `f64` register is used when the type is known
   (annotation or inference) and the operation is exactly the generic one
   (`+` on two `f64` is `+` on two numbers). `i32` arithmetic may overflow
   exactly as `number` arithmetic would, so typed `i32` addition is only used
   where the result is `|0`, an index, or proven in range; otherwise the value is
   `f64`. This is already true of the current `i32`/`f64` slice, and `as i32` is
   the explicit wrap.
2. **Array element kinds.** An `Array` gets a hidden element kind (`smi`,
   `double`, `generic`), as V8 does. Reads and writes in typed code are guarded by
   the kind and bounds, with a fallback. The kind is stored without a new flag bit
   (class id or a header field). Writes of another kind transition the array. All
   existing write paths already funnel through a few functions, and the audit for
   them is the work item.
3. **Property access.** Inline caches on shapes (done). Sealed classes give
   constant offsets without a shape check when the class is sealed.
4. **Direct calls** to known functions (done for typed global functions).

None of these require the program to be annotated for correctness. Annotations
only make the compiler certain earlier.

## 5. Direct register emission

Goal: the parser produces register IR directly (`IRFunc`, `src/compiler/ir.h`),
so typed TypeScript functions never pass through the stack bytecode.

### 5.1 Why

- The stack opcode space is full (256). New operations need no stack opcode.
- `stack2reg` has to rediscover registers and types that the parser already
  knew, and it can only ever be a lowering of what the stack form can express.
- Typed code can be emitted in one pass: `i32`/`f64` registers allocated at
  declaration, expressions evaluated into destination registers.

### 5.2 Not changing

The stack path stays as the **only** path for what direct emission does not yet
cover, and it stays a lowering (`stack2reg`) with the stack interpreter retired
once coverage is complete. No new stack opcodes are added. New operations
(composite types, packed lists, sealed field access) exist **only** as register
ops and are emitted only by direct emission. A function that needs them and is
not yet supported by direct emission is a compile time error in "use types"
mode, never a silent downgrade.

### 5.3 Design

Selection is per function, decided before parsing the body (as `"use types"` is
already): a function is *direct eligible* when it is in "use types" code and the
body uses only supported constructs. Because the parser is single pass,
eligibility cannot be known up front, so v1 uses **optimistic emission with
abort**: the function body is parsed into the register IR, and if an unsupported
construct appears, the parser rewinds (the token stream supports re-seeking, as
`js_is_type_call` already does) and parses the function again through the stack
path. Nested functions are independent units.

Expression emission follows an *expected destination* convention:

```
int emit_expr(ExprCtx *c, Node-less parser state, uint32_t want, IRType hint)
// returns the register holding the value; allocates a temp when want == NONE
```

- A local variable is a fixed register; reading it returns that register with no
  copy (copy propagation is then free). Assignments write the destination
  directly.
- Temporaries come from a stack discipline allocator, released at statement
  end, so register count stays small.
- Typed arithmetic emits the typed op when both operand types are known; a mixed
  or unknown operand emits the `any` op, so the generic semantics hold.
- Control flow uses `IRFunc::new_label` / `bind` and the fused compare and
  branch ops. `&&`, `||`, `??`, `?.` and the conditional expression emit branches
  into the destination register.
- Source positions: `IRFunc::cur_src_pc` is stamped from the token position, so
  backtraces and line numbers keep working without a stack bytecode offset.
- Closures: captured variables use the existing cell / var-ref mechanism; a
  captured local lives in a cell register. Unsupported at first (falls back).
- Exceptions, generators, async, `with`, `eval`, destructuring and class bodies
  are out of the first slice and fall back.

### 5.4 Differential testing

While both paths exist, a test mode (`QJS_DIRECT=0|1`) compiles each eligible
function both ways and the harness runs the test corpus under both. The register
verifier and the existing fuzz targets already apply to the output. Coverage is
tracked like the converter coverage counters: functions emitted directly versus
falling back, and the reason for each fallback.

### 5.5 Order

1. Scalar slice: locals, `i32`/`f64`/`boolean`, arithmetic, comparisons,
   `if`/`while`/`for`, calls of known functions, return.
2. Objects and arrays: property access with inline caches, element access with
   the element kind guards, literals.
3. Strings, template literals, `typeof`, `instanceof`, `in`.
4. Closures and captured variables.
5. Destructuring, spread, optional chaining, `for...of`/`for...in`.
6. `try`/`catch`/`finally`, generators, async.
7. Classes (structural checking first, sealed layout after).
8. Retire the stack interpreter and the stack to register converter once the
   fallback reasons are empty for the whole test corpus.

## 6. TypeScript syntax coverage

Done: type aliases, interfaces (including `extends`), generics on functions,
classes, aliases, interfaces and calls, optional parameters, `as`, `satisfies`,
angle-bracket assertions (`<T>e`), `!`, `declare` (also `declare global` and
`declare module`), `enum` / `const enum` with reverse mapping and merging of
declarations of the same name, parameter properties, `abstract`, `readonly`,
`unique symbol`, definite assignment, `this` parameters, annotated destructured
parameters, auto-accessors (`accessor x = v`, lowered to a private field and a
getter and setter on the class), `namespace` (merged blocks, nested and dotted
names; exports are copied onto the namespace object), decorators (see below) and
module syntax: `import type`, `export type`, `type` modifiers on specifiers,
`export declare / abstract / namespace`, `import A = N.b` aliases.

Known gaps:
- namespace: reassigning an exported `let` or `var` is not copied to the namespace
  object, and a later merged block sees earlier exports as read-only copies taken when
  the block starts (at most 64 exported names per script).
- decorators: classes (declarations and expressions), methods, getters, setters, fields and auto-accessors, public, private
  and computed, with `access` and `addInitializer`; all decorator expressions of a class run at the member position instead
  of before the class. A replacement for a decorated private method must be a bytecode function (it takes the
  original home object).
- computed names in auto-accessors.
- `import x = require("m")` gives the module namespace object; for a module that uses `export =` the value is `x.default`.
- a re-opened `enum E` block cannot name members of an earlier block bare.
