"use strict";
function assert(a, b, m) { if (a !== b) throw Error("assertion failed: got |" + a + "|, expected |" + b + "|" + (m ? " (" + m + ")" : "")); }
function rejects(src, re) {
    try { (0, eval)(src); } catch (e) {
        assert(e instanceof SyntaxError, true, "SyntaxError for " + src);
        assert(re.test(e.message), true, e.message);
        return;
    }
    throw Error("accepted: " + src);
}
function accepts(src, expected) { assert((0, eval)(src), expected, src); }
const H = '"use types";\n';
rejects(H + "function f(a: f64): i32 { let x: i32 = a; return x; }", /f64.*i32 variable x/);
rejects(H + "function f(a: i32, b: i32): i32 { let x: i32 = a / b; return x; }", /i32 variable x/);
rejects(H + "function f(a: f64): i32 { return a; }", /return value/);
rejects(H + "function f(): i32 { let x: i32 = 1.5; return x; }", /i32 variable x/);
rejects(H + "function f(a: f64): i32 { let x: i32 = a * 2; return x; }", /i32 variable x/);
accepts(H + "(function f(a: f64): i32 { let x: i32 = a | 0; return x; })(7.9)", 7);
accepts(H + "(function f(a: i32): i32 { let x: i32 = a + 1; x++; x = x * 2; return x - 1; })(4)", 11);
accepts(H + "(function f(a: i32): i32 { let x: i32 = a % 3; x = -x; return x; })(8)", -2);
accepts(H + "(function f(a: i32): f64 { let x: f64 = a / 2; return x; })(5)", 2.5);
accepts(H + "(function f(a): i32 { let x: i32 = a; return x; })(5)", 5);
/* calls of typed function declarations */
const W = (body) => H + "(function(){\n" + body + "\n})()";
rejects(W("function g(a: i32): i32 { return a; }\nfunction f(x: f64): i32 { return g(x); }\nreturn f(1);"), /argument 1.*'g'/);
rejects(W("function g(a: i32, b: i32): i32 { return a + b; }\nfunction f(): i32 { return g(1); }\nreturn f();"), /argument 2.*'g'/);
rejects(W("function g(a: i32): i32 { return a; }\nreturn g(1.5);"), /argument 1.*'g'/);
accepts(W("function g(a: i32): i32 { return a * 2; }\nfunction f(x: f64): i32 { return g(x | 0); }\nreturn f(4.9);"), 8);
accepts(W("function g(a: f64): f64 { return a / 2; }\nfunction f(x: i32): f64 { return g(x); }\nreturn f(5);"), 2.5);
accepts(W("function fib(n: i32): i32 { return n < 2 ? n : fib(n - 1) + fib(n - 2); }\nreturn fib(15);"), 610);
accepts(W("function g(a: i32): i32 { return a + 1; }\nfunction f(): i32 { let x: i32 = g(1); return x; }\nreturn f();"), 2);
/* the result type of a call is known: an f64 result cannot go in an i32 */
rejects(W("function g(a: i32): f64 { return a / 2; }\nfunction f(): i32 { let x: i32 = g(1); return x; }\nreturn f();"), /i32 variable x/);
/* untyped callers still go through the entry check */
accepts(W("function g(a: i32): i32 { return a + 1; }\nconst h = g;\nreturn h(4);"), 5);
accepts(W("function g(a: i32): i32 { return a + 1; }\ntry { g('x'); } catch (e) { return e instanceof TypeError ? 1 : 0; }"), 1);
/* a typed function declaration cannot be reassigned */
accepts(W("function g(a: i32): i32 { return a; }\ntry { g = null; } catch (e) { return e instanceof TypeError ? 1 : 0; }"), 1);
/* messages tell a missing argument from a mistyped one, and carry the line */
function errorOf(src) { try { (0, eval)(src); } catch (e) { return e; } throw Error("accepted: " + src); }
let e1 = errorOf(W("function g(a: i32, b: i32): i32 { return a + b; }\nfunction f(): i32 { return g(1); }\nreturn f();"));
assert(/missing argument 2/.test(e1.message), true, e1.message);
let e2 = errorOf(W("function g(a: i32): i32 { return a; }\nfunction f(x: f64): i32 {\n\n  return g(x);\n}\nreturn f(1);"));
assert(/cannot pass an f64 as argument 1/.test(e2.message), true, e2.message);
assert(/<input>:6:/.test(e2.stack), true, e2.stack);
console.log("typecheck calls OK");
/* typed function declarations at the top level of a script (each name is a
   global lexical constant, so every test uses its own) */
rejects(H + "function ga1(a: i32): i32 { return a; }\nfunction fa1(x: f64): i32 { return ga1(x); }", /argument 1.*'ga1'/);
rejects(H + "function ga2(a: i32): i32 { return a; }\nga2(1.5);", /argument 1.*'ga2'/);
rejects(H + "function ga3(a: i32, b: i32): i32 { return a; }\nga3(1);", /missing argument 2.*'ga3'/);
rejects(H + "function ga4(a: i32): f64 { return a / 2; }\nfunction fa4(): i32 { let x: i32 = ga4(1); return x; }", /i32 variable x/);
accepts(H + "function ga5(a: i32): i32 { return a + 1; }\nfunction fa5(x: i32): i32 { let y: i32 = ga5(x); return y; }\nfa5(4);", 5);
/* a typed global function cannot be reassigned or replaced */
accepts(H + "function ga6(a: i32): i32 { return a; }\ntry { ga6 = null; } catch (e) { e instanceof TypeError ? 1 : 0; }", 1);
assert(typeof globalThis.ga6, "undefined");
accepts("function ga7() { return 1; }\nga7();", 1);
console.log("typecheck globals OK");
/* Float64Array and Int32Array annotations */
accepts(W("function sum(a: Float64Array, n: i32): f64 { let s: f64 = 0; for (let i: i32 = 0; i < n; i++) s = s + a[i]; return s; }\nreturn sum(new Float64Array([1, 2, 3.5]), 3);"), 6.5);
accepts(W("function fill(a: Int32Array, n: i32): i32 { for (let i: i32 = 0; i < n; i++) a[i] = i * 2; return a[n - 1]; }\nreturn fill(new Int32Array(4), 4);"), 6);
/* typed accesses are bounds checked: a read past the end is a RangeError, not undefined */
accepts(W("function rd(a: Float64Array, i: i32): f64 { return a[i]; }\ntry { rd(new Float64Array(2), 2); } catch (e) { return e instanceof RangeError ? 1 : 0; }"), 1);
accepts(W("function wr(a: Int32Array, i: i32): i32 { a[i] = 1; return 0; }\ntry { wr(new Int32Array(2), -1); } catch (e) { return e instanceof RangeError ? 1 : 0; }"), 1);
/* the class is checked at the function entry */
accepts(W("function rd(a: Float64Array): f64 { return a[0]; }\ntry { rd(new Int32Array(2)); } catch (e) { return e instanceof TypeError ? 1 : 0; }"), 1);
accepts(W("function rd(a: Float64Array): f64 { return a[0]; }\ntry { rd([1]); } catch (e) { return e instanceof TypeError ? 1 : 0; }"), 1);
/* the element type is known: an f64 element cannot go to an i32 variable */
rejects(W("function f(a: Float64Array): i32 { let x: i32 = a[0]; return x; }"), /i32 variable x/);
accepts(W("function f(a: Int32Array): i32 { let x: i32 = a[1]; return x; }\nreturn f(new Int32Array([5, 7]));"), 7);
accepts(W("function f(a: Float64Array): f64 { a[1] = 2; a[0] = a[1] * 1.5; return a[0]; }\nreturn f(new Float64Array(2));"), 3);
console.log("typecheck arrays OK");
/* f64 accumulators and mixed integer/double variables */
accepts(W("function acc(n: i32): f64 { let s: f64 = 0; for (let i: i32 = 0; i < n; i++) s = s + i * 0.5; return s; }\nreturn acc(10);"), 22.5);
accepts(W("function acc(n: i32): f64 { let s: f64 = 0; for (let i: i32 = 0; i < n; i++) s = s + i * 0.5; return s; }\nreturn acc(0);"), 0);
accepts("(function(n){ let x = 0; for (let i = 0; i < n; i++) x = x + 0.25; return x; })(8)", 2);
accepts("(function(n){ let x = 0; for (let i = 0; i < n; i++) x = x + 0.25; return 1 / x; })(0)", Infinity);
console.log("typecheck f64 accumulator OK");
/* pre-increment indexes, chained and compound element assignments */
accepts(W("function f(x: Float64Array, n: i32): f64 { let c: i32 = 0; let s: f64 = 0; for (let i: i32 = 0; i < n; i++) s = s + x[++c]; return s; }\nreturn f(new Float64Array([0, 1, 2, 3.5]), 3);"), 6.5);
accepts(W("function f(x: Float64Array, n: i32): f64 { let c: i32 = 0; let l: f64 = 0; for (let i: i32 = 0; i < n; i++) l = x[c] = l + 1.5; return x[2] + l; }\nreturn f(new Float64Array(4), 3);"), 4.5);
accepts(W("function f(x: Float64Array, a: f64): f64 { x[1] += a * 2; x[1] *= 2; return x[1]; }\nreturn f(new Float64Array([0, 1]), 1.5);"), 8);
accepts(W("function f(x: Int32Array): i32 { let c: i32 = 0; x[c++] = x[c] = 7; return x[0] + x[1]; }\nreturn f(new Int32Array(2));"), 14);
accepts(W("function f(x: Float64Array): f64 { let c: i32 = 3; try { return x[++c]; } catch (e) { return e instanceof RangeError ? -1 : -2; } }\nreturn f(new Float64Array(4));"), -1);
console.log("typecheck array forms OK");
/* TypeScript surface: aliases, interfaces, ignored types, optional parameters, assertions */
accepts(W("type Vec = Float64Array;\nfunction f(a: Vec): f64 { return a[1]; }\nreturn f(new Float64Array([1, 2]));"), 2);
accepts(W("type N = i32;\ntype Pair<T> = [T, T];\nfunction f(a: N, b?: string): N { let x: N = a + 1; return x; }\nreturn f(4);"), 5);
accepts(W("interface P<T> extends Q, R { x: T; y?: number }\ninterface Q { a: i32 }\nreturn 3;"), 3);
accepts(W("function f(a: i32 | string, b: Array<Array<i32>>, c: { x: i32 }): i32 { return (a as i32) + 1; }\nreturn f(2, [], { x: 1 });"), 3);
accepts(W("function f(a: f64): f64 { return (a as f64) * 2; }\nreturn f(1.5);"), 3);
accepts(W("const type = 5; let as = 2; return type + as;"), 7);
rejects(W("type N = i32;\nfunction f(a: f64): N { let x: N = a; return x; }\nreturn f(1);"), /i32 variable x/);
accepts(W("function f(a: i32 | null): i32 { const b = a!; return b! + 1; }\nreturn f(4) + (1 !== 2 ? 1 : 0) + (!false ? 1 : 0);"), 7);
rejects("(function(){ let a = 1; return a!; })()", /expecting/);
accepts(W("enum Dir { Up = 10, Down, Left, S = 'x' }\nconst enum K { A = 1, B }\nlet d: i32 = Dir.Down;\nreturn d + Dir.Left + K.B + Dir.S.length;"), 11 + 12 + 2 + 1);
accepts(W("enum E { A = -1 + 3, B = 7 }\nreturn E.A * 100 + E.B;"), 207);
rejects(W("function g() { return 1; }\nenum E { A = g(), B }"), /needs an initializer/);
/* numeric members have the TypeScript reverse mapping, string members do not */
accepts(W("enum D { Up = 10, Down, S = 'x' }\nreturn D[10] + D[11] + (D['x'] === undefined ? 'n' : 'y') + D[D.Up];"), "UpDownnUp");
accepts(W("enum E { A = -1 + 3, B = 7 }\nreturn E[2] + E[7] + Object.keys(E).length;"), "AB4");
accepts(W("enum F { A = 'a', B = 1 + 1 }\nreturn (F['a'] === undefined ? 'n' : 'y') + F[2];"), "nB");
rejects("enum E { A }", /unsupported keyword: enum/);
accepts(W("function id<T>(x: T): T { return x; }\nfunction p<A, B extends Array<A> = A[]>(a: A, b: B): A { return a; }\nlet x = 1, y = 2, z = 3;\nreturn id<i32>(4) + id<Array<Array<i32>>>([[1]])[0][0] + p<i32, i32[]>(7, [1]) + ((x < y) > (z) ? 100 : 0) + (x < y ? 10 : 0);"), 22);
accepts(W("declare const V: string;\ndeclare function ext(a: i32): i32;\ndeclare class Foo { x: i32; m(): void }\ndeclare type Q = i32\nreturn typeof ext;"), "undefined");
rejects("function f<T>(x) { return x; }", /expecting|unexpected/);
/* the rest of the TypeScript type grammar is parsed and erased */
accepts(W([
  "type K = keyof { a: 1 };",
  "type RO = readonly string[];",
  "type RO2 = ReadonlyArray<readonly [number, string]>;",
  "type Idx = { a: number[] }['a'][number];",
  "type Cond<T> = T extends string ? 'S' : T extends number ? 'N' : never;",
  "type Inf<T> = T extends (infer U)[] ? U : never;",
  "type Fn = <T>(x: T, ...rest: any[]) => T;",
  "type Ctor = new (a: number) => object;",
  "type ACtor = abstract new () => object;",
  "type Neg = -1 | 0 | 1n;",
  "type Tpl = `a${string}b${number}`;",
  "type Mapped = { [K in 'a' | 'b' as `get${K}`]: K };",
  "type Ty = typeof Math.PI;",
  "type Imp = import('x').T<string>;",
  "type Par = (string | number)[];",
  "type U = unique symbol;",
  "function isS(x: any): x is string { return typeof x === 'string'; }",
  "function asrt(x: any): asserts x is string { }",
  "function asrt2(x: any): asserts x { }",
  "class Cc { m(): this is Cc { return true; } }",
  "const x = ({ a: 1 }) satisfies { a: number };",
  "const y = 5 satisfies number as number;",
  "return isS('a') + ':' + x.a + y + typeof asrt + typeof asrt2;"
].join('\n')), "true:15functionfunction");
accepts(W("type readonly = number; type keyof = string; let a: readonly = 1; let b: keyof = 's'; return a + b;"), "1s");
accepts(W("type G<in out T, const U> = T | U; function f<in T, out U>(x: T): U { return x as any; } return f(3);"), 3);
rejects(W("type A = ;"), /type name expected/);
rejects(W("type A = T extends U ? V;"), /':' expected/);
rejects(W("type A = `a${string;"), /expected '}'/);
/* boolean, string and object are checked at run time */
const CHK = "function s(a: string): string { return a + '!'; }\nfunction b(a: boolean): boolean { return !a; }\nfunction o(a: object): object { return a; }\nfunction bad(): string { return 1 as any; }\n";
const chk = (call) => W(CHK + "try { " + call + "; return 'no'; } catch (e) { return e.message; }");
accepts(W(CHK + "let x: string = 'q'; return s('a') + b(true) + typeof o({}) + x;"), "a!falseobjectq");
accepts(chk("s([1][0])"), "string expected");
accepts(chk("b([0][0])"), "boolean expected");
accepts(chk("o([null][0])"), "object expected");
accepts(chk("o([1][0])"), "object expected");
accepts(chk("bad()"), "string expected");
accepts(W("function f(a: string | null, b?: boolean): i32 { return a === null ? 0 : 1; }\nreturn f(null) + f('x', 1);"), 1);
accepts(W("function f(a: string, b: boolean, c: object, d: f64, e: i32, g: Float64Array, h: Int32Array): i32 { return e; }\nreturn f('', true, {}, 1, 2, new Float64Array(1), new Int32Array(1));"), 2);
/* call sites with known argument types */
rejects(W("function g(a: string): i32 { return 1; }\nfunction f(x: i32): i32 { return g(x); }\nreturn f(1);"), /an i32 as argument 1 of 'g' \(a string parameter\)/);
rejects(W("function g(a: i32): i32 { return 1; }\nfunction f(x: string): i32 { return g(x); }\nreturn f('');"), /a string as argument 1/);
rejects(W("function g(a: Float64Array): i32 { return 1; }\nfunction f(x: Int32Array): i32 { return g(x); }\nreturn 0;"), /an Int32Array as argument 1/);
rejects(W("function g(a: f64): i32 { return 1; }\nfunction f(x: boolean): i32 { return g(x); }\nreturn 0;"), /a boolean as argument 1/);
accepts(W("function g(a: object): i32 { return 1; }\nfunction f(): i32 { return g(f); }\nreturn f();"), 1);
/* TypeScript class and function syntax: all the annotations are erased */
accepts(W([
  "interface I { x: number }",
  "abstract class Base<T> implements I { abstract m(): number; protected constructor(public x: number, private readonly y: T, z?: string) { } n(): number { return this.m() + this.x; } }",
  "class D extends Base<string> { static s: number = 4; declare q: number; r?: number; t!: string; [k: string]: any;",
  "  constructor(a: number, public b: number = 2) { super(a, 'y'); }",
  "  override m(): number { return this.b; }",
  "  id<U>(v: U): U; id(v: any): any { return v; }",
  "  get g(): number { return 1; } set g(v: number) { } }",
  "const d = new D(10);",
  "return d.n() + ':' + d.x + d.b + D.s + d.id<number>(7) + ('r' in d);"
].join('\n')), "12:1024" + "7true");
accepts(W("function f(this: Object, a: number): number; function f(this: Object, a: any): any { return a; } return f.call({}, 7);"), 7);
accepts(W("const f = <T,>(x: T): T => x; const g = async <T,>(x: T) => x; const h = (x: number): number => x * 2; return f(3) + h(4) + typeof g;"), "11function");
accepts(W("class A<T> { constructor(public v: T) {} } return new A<number>(4).v;"), 4);
accepts(W("var a: number = 1, b: string = 'x'; let c: number; c = 2; try { throw 3 } catch (e: unknown) { return a + b + c + e; }"), "1x23");
accepts(W("const o = { m<T>(x: T): T { return x; } }; const p: any = { a: { b: 5 } }; return o.m(5) + p?.a!.b;"), 10);
console.log("typecheck typescript OK");
