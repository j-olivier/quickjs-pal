/* tests for the "use types" mode (i32 and f64 annotations) */

function assert(actual, expected, message) {
    if (arguments.length == 1)
        expected = true;
    if (Object.is(actual, expected))
        return;
    throw Error("assertion failed: got |" + actual + "|" +
                ", expected |" + expected + "|" +
                (message ? " (" + message + ")" : ""));
}

function assert_throws(expected_error, func, message)
{
    var err = false;
    try {
        func();
    } catch(e) {
        err = true;
        if (!(e instanceof expected_error))
            throw Error("unexpected exception type " + e + (message ? " (" + message + ")" : ""));
    }
    if (!err)
        throw Error("expected exception" + (message ? " (" + message + ")" : ""));
}

/* compile and run the source as global code */
function run(src) {
    return (0, eval)(src);
}

/* ---- arithmetic ---- */
var t = run(`"use types";
(function() {
    function add(a: i32, b: i32): i32 { return a + b; }
    function sub(a: i32, b: i32): i32 { return a - b; }
    function mul(a: i32, b: i32): i32 { return a * b; }
    function div(a: i32, b: i32): f64 { return a / b; }
    function fadd(a: f64, b: f64): f64 { return a + b; }
    function mix(a: i32, b: f64): f64 { return a + b * 2; }
    function neg(a: f64): f64 { return -a; }
    function toi(x: f64): i32 { return x | 0; }
    function shr(x: i32): f64 { return x >>> 0; }
    return { add, sub, mul, div, fadd, mix, neg, toi, shr };
})()`);

assert(t.add(2, 3), 5);
assert(t.add(2147483647, 1), -2147483648, "add wraps");
assert(t.sub(-2147483648, 1), 2147483647, "sub wraps");
assert(t.mul(65536, 65536), 0, "mul wraps");
assert(t.mul(46341, 46341), -2147479015, "mul wraps 2");
assert(t.mul(0, -5), 0, "mul has no -0 for i32");
assert(t.div(1, 2), 0.5);
assert(t.fadd(0.1, 0.2), 0.1 + 0.2);
assert(t.fadd(1, 2), 3);
assert(t.mix(1, 0.25), 1.5);
assert(Object.is(t.neg(0), -0), true);
assert(t.toi(3.9), 3);
assert(t.toi(-1.5), -1);
assert(t.toi(4294967301), 5);
assert(t.shr(-1), 4294967295);

/* ---- run time checks of the arguments ---- */
assert(t.add(1.0, 2), 3, "integral float is accepted");
assert_throws(TypeError, () => t.add(1.5, 2), "fractional");
assert_throws(TypeError, () => t.add("1", 2), "string");
assert_throws(TypeError, () => t.add(undefined, 2), "undefined");
assert_throws(TypeError, () => t.add(2147483648, 2), "out of range");
assert_throws(TypeError, () => t.add(NaN, 2), "NaN");
assert_throws(TypeError, () => t.add(1n, 2), "bigint");
assert_throws(TypeError, () => t.fadd("a", 1), "string f64");
assert_throws(TypeError, () => t.fadd({}, 1), "object f64");
assert_throws(TypeError, () => t.fadd(), "missing f64");
assert(t.fadd(1.5, 2), 3.5);
assert(t.fadd(NaN, 2), NaN, "NaN is a valid f64");

/* ---- return values and local variables ---- */
t = run(`"use types";
(function() {
    function r(x): i32 { return x; }
    function noret(): i32 { }
    function bare(): f64 { return; }
    function loc(v) { let x: i32 = 0; x = v; return x; }
    function loc2(v) { let x: f64 = 1; x = v; return x; }
    function inc(): i32 { let x: i32 = 2147483647; x++; return x; }
    function cst(): i32 { const c: i32 = 40; return c + 2; }
    function init(v): i32 { let x: i32 = v; return x; }
    return { r, noret, bare, loc, loc2, inc, cst, init };
})()`);
assert(t.r(2), 2);
assert_throws(TypeError, () => t.r(1.5), "bad return");
assert_throws(TypeError, () => t.r("a"), "bad return string");
assert_throws(TypeError, () => t.noret(), "missing return");
assert_throws(TypeError, () => t.bare(), "bare return");
assert(t.loc(3), 3);
assert_throws(TypeError, () => t.loc(1.5));
assert_throws(TypeError, () => t.loc("x"));
assert(t.loc2(2.5), 2.5);
assert_throws(TypeError, () => t.loc2("x"));
assert_throws(TypeError, () => t.inc(), "++ does not wrap");
assert(t.cst(), 42);
assert(t.init(7), 7);
assert_throws(TypeError, () => t.init(7.5));

/* ---- control flow ---- */
t = run(`"use types";
(function() {
    function sum(n: i32): i32 {
        let s: i32 = 0;
        for (let i: i32 = 0; i < n; i++) s = s + i;
        return s;
    }
    function cond(c: i32, a: i32, b: f64): f64 {
        let r: f64 = c ? a : b;
        return r;
    }
    function logic(a: i32, b: i32): i32 {
        let r: i32 = (a && b) || 7;
        return r;
    }
    function tc(n: i32): i32 {
        let r: i32 = 0;
        try { if (n) throw 1; r = 1; } catch (e) { r = 2; } finally { r = r + 10; }
        return r;
    }
    function sw(n: i32): i32 {
        let r: i32 = 0;
        switch (n) { case 1: r = 10; break; case 2: r = 20; default: r = r + 1; }
        return r;
    }
    function nested(n: i32): i32 {
        let c: i32 = 0;
        outer: for (let i: i32 = 0; i < n; i++) {
            for (let j: i32 = 0; j < n; j++) {
                if (j == 3) continue outer;
                if (i == 5) break outer;
                c = c + 1;
            }
        }
        return c;
    }
    function fib(n: i32): i32 { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
    function* gen(n: i32) { let i: i32 = 0; while (i < n) yield i++; }
    function wh(n: f64): f64 { let x: f64 = n; while (x > 1) x = x / 2; return x; }
    return { sum, cond, logic, tc, sw, nested, fib, gen, wh };
})()`);
function ref_sum(n) { let s = 0; for (let i = 0; i < n; i++) s = (s + i) | 0; return s; }
assert(t.sum(10), 45);
assert(t.sum(100000), ref_sum(100000), "wrapping loop");
assert(t.cond(1, 5, 2.5), 5);
assert(t.cond(0, 5, 2.5), 2.5);
assert(t.logic(3, 4), 4);
assert(t.logic(0, 4), 7);
assert(t.tc(0), 11);
assert(t.tc(1), 12);
assert(t.sw(1), 10);
assert(t.sw(2), 21);
assert(t.sw(3), 1);
assert(t.nested(10), 15);
assert(t.fib(20), 6765);
assert([...t.gen(3)].join(), "0,1,2");
assert(t.wh(100), 100 / 128);

/* ---- functions inside typed code, closures, classes, arrows ---- */
t = run(`"use types";
(function() {
    function mk() { let x: i32 = 1; return () => x + 1; }
    const arrow = (a: i32, b: i32) => a + b;
    class K {
        m(a: i32): i32 { return a * 2; }
        static s(a: f64): f64 { return a / 2; }
    }
    const o = { f(a: i32): i32 { return a + 1; } };
    function inner() {
        function g(a: i32): i32 { return a - 1; }
        return g(5);
    }
    return { mk, arrow, K, o, inner };
})()`);
assert(t.mk()(), 2);
assert(t.arrow(1, 2), 3);
assert_throws(TypeError, () => t.arrow(1.5, 2));
assert(new t.K().m(4), 8);
assert_throws(TypeError, () => new t.K().m(4.5));
assert(t.K.s(5), 2.5);
assert(t.o.f(1), 2);
assert(t.inner(), 4);

/* the directive can also be placed in a function body */
var f = run(`(function(a: i32) { "use types"; let x: i32 = a * a; return x; })`);
assert(f(3), 9);
assert(f(65536), 0);
assert_throws(TypeError, () => f(1.5));

/* untyped code is not affected */
assert(run(`(function(a, b) { return a + b; })(2147483647, 1)`), 2147483648);

/* ---- compile time errors ---- */
function syntax_error(src, message) {
    assert_throws(SyntaxError, () => run(src), message);
}
syntax_error(`function f(a: i32) { return a; }`, "annotation without directive");
syntax_error(`function f(): i32 { return 1; }`, "return type without directive");
syntax_error(`function f() { let x: i32 = 1; }`, "variable without directive");
/* a var annotation is erased (TypeScript compatible), not checked */
assert(run(`"use types"; (function() { var x: i32 = 1; return x + 1; })()`), 2);
/* without an initializer the annotation is erased */
assert(run(`"use types"; (function() { let x: i32; x = 3; return x; })()`), 3);
syntax_error(`"use types"; function f() { let x: = 1; }`, "type name expected");
syntax_error(`"use types"; function f() { let x: Array<i32 = 1; }`, "expected in the type");
syntax_error(`"use types"; type A = ; function f() {}`, "type name expected");
syntax_error(`function f(x: string) {}`, "require the \"use types\"");
syntax_error(`function f(x?: string) {}`, "require the \"use types\"");
assert(run(`"use types"; (function() { function f(a: i32 = 1) { return a + 1; } return f() + f(5); })()`), 8);
assert(run(`"use types"; (function() { function f(...a: number[]) { return a.length; } return f(1, 2); })()`), 2);
assert(run(`"use types"; (function() { function* f(): Generator<number> { yield 1; yield 2; } return [...f()].length; })()`), 2);
syntax_error(`"use types"; function f() { let x: i32 = 1; return () => { x = 2; }; }`, "closure assignment");
syntax_error(`"use types"; function f(a: i32) { return () => { a = 2; }; }`, "closure assignment of an argument");
syntax_error(`"use types"; function f() { let x: i32 = 1; eval("x"); }`, "eval");
syntax_error(`"use types"; function f() { with ({}) { } }`, "with is strict");

/* enum declarations of the same name merge, and a destructured parameter can be annotated */
assert(run('"use types"; (function() { enum E { A = 1 } enum E { B = 2 } return E.A + E.B + E[2]; })()'), "3B");
assert(run('"use types"; (function() { function f({ a, b }: { a: number; b: string }, [c]: number[] = [4]): number { return a + c; } return f({ a: 1, b: "x" }); })()'), 5);

/* namespaces: exports are copied onto the merged namespace object */
assert(run('"use types"; (function() { namespace N { export const a = 1; export function f(x: number): number { return x + a; } const h = 7; export namespace I { export const z = 9; } } namespace N { export const b = 2; } namespace A.B { export const d = 4; } return [N.a, N.f(10), N.b, N.I.z, typeof N.h, A.B.d].join(); })()'), "1,11,2,9,undefined,4");

/* angle-bracket type assertions */
assert(run('"use types"; (function() { const id = <T>(x: T): T => x; return [<number>3, <string><unknown>"x", <i32>7.9, id(5), <number>1 + 2].join(); })()'), "3,x,7,5,3");

/* auto-accessors: the getter and setter are on the prototype */
assert(run('"use types"; (function() { class A { accessor x = 1; static accessor s = 10; accessor y: number; } const a = new A(); a.x = a.x + 4; a.y = 7; A.s = 11; return [a.x, A.s, a.y, Object.keys(a).length, typeof Object.getOwnPropertyDescriptor(A.prototype, "x").get].join(); })()'), "5,11,7,0,function");

/* assignments to exported namespace variables are mirrored onto the namespace object */
assert(run('"use types"; (function() { namespace N { export let n = 1; export var m = 2; export function inc() { n++; m += 10; } export function set(v) { n = v; } n = 5; } const r = [N.n, N.m]; N.inc(); r.push(N.n, N.m); N.set(42); r.push(N.n); namespace N { export function f() { let n = 7; n++; return n; } } r.push(N.f(), N.n); return r.join(); })()'), "5,2,6,12,42,8,42");

/* decorators: class, method, getter and field */
assert(run('"use types"; (function() { const log = []; function tr(fn, ctx) { log.push(ctx.kind + ":" + String(ctx.name)); return function (...a) { return "w" + fn.apply(this, a); }; } function keep(fn, ctx) { } function twice(_, ctx) { return (v) => v * 2; } function plus(n) { return (_, ctx) => (v) => v + n; } function seal(cls, ctx) { log.push(ctx.kind); return class extends cls { sealed = true; }; } @seal class A { @tr m() { return 1; } @keep @tr static s() { return 2; } @tr get g() { return 3; } @twice @plus(1) x = 5; } const a = new A(); return [a.m(), A.s(), a.g, a.x, a.sealed, log.join("|")].join(); })()'), "w1,w2,w3,12,true,method:m|method:s|getter:g|class");

/* decorator context: access and addInitializer (class) */
assert(run('"use types"; (function() { const log = []; const o = { foo: 1 }; function d(c, ctx) { ctx.addInitializer(function () { log.push("init:" + this.name); }); return c; } function g(v, ctx) { log.push(ctx.access.has(o), ctx.access.get(o)); ctx.access.set(o, 9); return v; } @d class A { @g foo() {} } log.push(o.foo); return log.join(); })()'), "true,1,init:A,9");

console.log("types OK");
