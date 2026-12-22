# Register VM instruction format (design note)

Status: proposal, nothing implemented. Branch `type_experiment`.
Goals: typed registers, no GC-unsafe or out-of-bounds access reachable from any
byte sequence that passes the loader, no compatibility with the stack bytecode.

## 1. Principles

1. **Every instruction is a whole number of 32-bit words**, 4-byte aligned. The
   decoder never reads a partial instruction; one bounds check per instruction
   (`pc + len <= end`) covers all operand reads.
2. **The verifier decides, the interpreter trusts.** The loader runs a single
   linear verification pass; after it passes, the interpreter does no register,
   constant, jump or type checks. Anything not provable at load time stays a
   runtime check inside the instruction (array bounds, property lookup).
3. **Registers are typed statically per function.** A register has one type for
   its whole life (or is `any`). Type changes go through explicit conversion
   instructions. This removes tag checks from typed code and makes the verifier
   a simple per-register type table, not a dataflow analysis.
4. **Opcode is 16 bits** (65536 slots): typed variants are a regular family, no
   short/temporary opcode tricks, and the "is it final" question disappears
   because the compiler passes use a separate IR, not the final opcode space.

## 2. Instruction word layout

Word 0 (always present), little-endian bit order: opcode in bits 0-15 (bit 15 =
wide), A in bits 16-23, B in bits 24-31.

```
 31        24 23        16 15                    0
+------------+------------+-----------------------+
|     B      |     A      |        opcode         |
+------------+------------+-----------------------+
```

Format classes (the opcode determines the class, so length is a table lookup):

| class | words | operands                                            |
|-------|-------|-----------------------------------------------------|
| R2    | 1     | A=dst, B=src                                        |
| R3    | 2     | word0 A=dst, B=src1; word1 byte0=src2, rest unused  |
| RI    | 2     | A=dst, B=unused; word1 = imm32 (i32 or float32 bits)|
| RK    | 2     | A=dst; word1 = constant pool index (u32)            |
| J     | 2     | A=cond reg (or unused); word1 = signed word offset  |
| CALL  | 2+n   | A=dst, B=argc; word1 = callee reg (bits 0-7) and this reg (8-15, callm only); [direct call: constant index word]; then the argument registers packed 4 per word (2 per word when wide) |
| IC    | +1    | any class can append one inline-cache word          |

Registers are 8-bit in word 0 (`r0..r255`). Functions needing more than 255
registers use the wide forms (`opcode | 0x8000`): A and B become 16-bit and the
operands move to following words. The wide bit is the only prefix; it keeps the
common case at one word and keeps the verifier's length table total.

Jump offsets are in **words**, relative to the next instruction, and must land
on an instruction start (the verifier keeps a bitmap of starts).

## 3. Register file

- Slot size is 8 bytes. `any` registers hold a NaN-boxed `JSValue`.
- Typed registers use the same slot as raw payload: `i32`, `f64`, `bool`,
  `ref<T>` (object pointer, class-checked at the boundary, never null unless
  `T?`). Raw `f64`/`i32` slots never need ref counting.
- Frame layout: `[args][locals][temps]`, sized once from the function header
  (`nregs`). The call instruction checks stack space once (`nregs` known), so
  there is no per-push overflow check.
- Reference-counted registers (`any`, `ref`) are tracked by a per-function
  bitmap `ref_mask`. Frame teardown and exception unwinding free exactly the
  registers whose bit is set and whose liveness says they hold a value. The
  verifier checks that every path leaves each ref register either empty or
  owning exactly one reference (no leak, no double free).

## 4. Opcode families

Naming: `<op>.<type>`; the type suffix selects the register types the verifier
expects.

- Moves/consts: `mov.any`, `mov.i32`, `mov.f64`, `ldk` (constant pool), `ldi`
  (imm32), `ldundef`, `ldnull`, `ldbool`.
- Arithmetic: `add|sub|mul|div|mod|neg|inc|dec` for `i32`, `f64`, `any`;
  bitwise and shifts for `i32`; `add.any` is the generic JS path (strings,
  bigint, valueOf).
- Compare+branch fused: `jlt.i32`, `jle.f64`, `jeq.any`, `jtrue`, `jfalse` ...
  (compare result never materialised when only a branch consumes it).
- Conversion: `i32_to_f64`, `f64_to_i32` (JS ToInt32 semantic), `box`, `unbox`
  (unbox is checked and may throw; `box` cannot fail).
- Property access: `getf`, `setf` (atom const + inline cache), `getidx`,
  `setidx`, `getarr.i32` (bounds check inside), typed-array variants.
- Calls: `call`, `callm` (method), `callnew`, `tailcall`, `ret`, `retundef`.
- Control: `jmp`, `throw`, `try_enter`/`try_leave` (handler table, not
  opcodes, see section 6).
- Rare operations stay as one opcode with a sub-op in the constant pool
  (`opx`), so the main space is not consumed by cold paths.

## 5. Verifier (load-time, per function)

Linear pass over the code array plus a worklist over jump targets.

Structural checks:
1. Code length is a multiple of 4; every opcode is defined; every instruction
   fits in the remaining bytes (length from the class table).
2. Every register operand `< nregs`; wide operands `< 65536`.
3. Every constant pool index `< nconst`, and the constant has the kind the
   opcode requires (atom for `getf`, function template for closures).
4. Every jump target is an instruction start inside the function; no jump into
   the middle of a multiword instruction.
5. Every exit path ends in `ret`, `retundef`, `throw` or `tailcall`; no fall-off.
6. Inline-cache words are only where the class says; their initial content is
   zero (the loader zeroes them, never trusts serialized values).

Type checks (per-register declared type, no inference):
7. Source/destination register types match the opcode suffix.
8. At a join point both predecessors agree on the type of every live register
   (guaranteed trivially by static register types; reduces to a liveness check
   for `ref_mask`).
9. `ref_mask` discipline from section 3.

The result is a `VerifiedFunction` flag; the interpreter entry asserts it in
debug builds and refuses unflagged functions in release builds.

## 6. Exceptions and handlers

No `catch`/`gosub` opcodes. A per-function **handler table** of
`{start_pc, end_pc, handler_pc, exc_reg}` (word offsets, verified like jump
targets, ranges nested properly). A throw looks up the table by pc, so normal
execution pays nothing. `finally` is lowered by the compiler into duplicated
code or a state register plus jump, which the verifier sees as plain jumps.

## 7. Serialization and relocation

- On-disk form is the verified word array with **symbolic** operands:
  constant indices, atom indices into a per-module atom table, jump offsets in
  words. Nothing is a raw pointer.
- Load: read, validate header (magic, version, counts, `nregs`, sizes against a
  caller limit), bounds-check each table, then run the verifier (section 5).
  Only after that is the code converted.
- Optional **link pass** after verification: rewrite opcode words into direct
  dispatch addresses (computed goto / threaded code) in a separate in-memory
  array, never in the serialized one. The link pass is a pure function of the
  verified code, so the serialized form stays position independent and can be
  hashed/signed. Inline-cache words are filled only at run time.
- Checksum/sig field in the header for cached bytecode; failure falls back to
  recompiling from source.

## 8. Interpreter dispatch

- 16-bit opcode indexes a table of handler addresses (computed goto where the
  compiler supports it, `switch` otherwise). 64K-capable index with only the
  defined range populated; the verifier guarantees only defined opcodes occur.
- Instruction fetch is `uint32_t` aligned loads; decoding A/B is shift and
  mask; no per-operand bounds checks.
- `ref`-typed register writes inline the release of the old value only when
  `ref_mask` says the register can hold a reference.

## 9. Open questions

1. **Register width**: 8-bit A/B with wide prefix vs fixed 16-bit everywhere
   (simpler decoder, more code size). Needs a measurement on real code.
2. **`any` vs typed default**: with no `"use types"` the compiler emits only
   `any` instructions; typed families are used when the type annotations or
   inference prove them. Decide how much inference the compiler does.
3. **Closures**: captured variables as boxed cells in registers (`ref<Cell>`)
   vs the current var-ref array. Boxed cells are verifier-friendly.
4. **Generators/async**: frame must be heap-copyable; confirm `nregs`-sized
   copy plus `ref_mask` is enough to suspend/resume.
5. **Debug info**: pc-to-line table keyed by word offset; keep it out of the
   verified code so stripping is free.
6. **Instruction count** estimate: ~600 opcodes with typed families; check
   that the handler table and verifier length table stay small and generated
   from one source (extend `quickjs-opcode.h` into an X-macro with class,
   operand kinds and register type signature per opcode).

## 10. Suggested order

1. Single opcode description table (name, class, operand kinds, type signature)
   generating the enum, length table, dumper and verifier rules.
2. IR in the compiler separate from final opcodes (replaces the temp opcodes).
3. Verifier + serializer for the new format, fuzzed with the existing
   `fuzz-bytecode` harness before the interpreter exists.
4. Interpreter for the `any` family only, run test262.
5. Typed families, then the link pass, then PS5 Octane comparison.

## 11. Inline cache measurements (PS5 devkit, clang -O2, no LTO)

Inline caches for `getf`/`setf` (own and depth-1 prototype hits keyed on
hashed shapes) were measured against the register VM without them, 5
interleaved Octane runs, medians:

| | before caches | with caches |
|---|---|---|
| Richards | 732 | 788 |
| RayTrace | 1341 | 1406 |
| Crypto | 802 | 763 |
| NavierStokes | 1835 | 1712 |
| Splay | 2963 | 2854 |
| Score | 1283 | 1289 |

Findings to build on later:

- The cost is code generation, not the cache logic. NavierStokes reads almost
  no properties in its hot loops, yet it lost 14% when the cache hit path and
  the miss handling (fill, `js_reg_get_field` inlined) lived in the
  interpreter function. Making only the fill functions `noinline` changed
  nothing. Compiling the hit paths out recovered about half. Moving the whole
  miss path into `js_reg_getf_slow` / `js_reg_setf_slow` recovered most of
  the rest (1580 -> 1730). About 6% is still unexplained, probably layout or
  register pressure in the dispatch function.
- Any code added to a case of the big dispatch function can slow unrelated
  opcodes. Keep case bodies to the hit path and call out of line for the rest.
  Re-measure arithmetic-only benchmarks (NavierStokes, Crypto) after each
  interpreter change, not just the benchmark the change targets.
- DeltaBlue and EarleyBoyer did not move: they are limited by something other
  than property lookup (functions still falling back to the stack VM, call
  overhead, generic dispatch).
- Ideas not tried: a per-site cache of the shape only (no kind byte, separate
  opcodes `getf_own` / `getf_proto` chosen when the cache fills), threaded
  dispatch, PGO or LTO to see if the layout effect goes away, an add-property
  transition cache for `setf`, depth-2 prototype hits.
- One Splay run in five scored 605 (latency 282) in the first measurement and
  was not reproduced in 16 further isolated runs or in the next full run, so
  it is treated as devkit interference.
