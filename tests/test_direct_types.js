/* typed code emitted directly as register code ("use types", run with QJS_DIRECT=1 or 2) */

function assert(actual, expected, message) {
    if (Object.is(actual, expected))
        return;
    throw Error("assertion failed: got |" + actual + "|, expected |" + expected + "|" +
                (message ? " (" + message + ")" : ""));
}

function throws(f, ctor, message) {
    try { f(); } catch (e) {
        if (!(e instanceof ctor))
            throw Error("unexpected exception " + e + (message ? " (" + message + ")" : ""));
        return;
    }
    throw Error("expected exception" + (message ? " (" + message + ")" : ""));
}

function run(src) { return (0, eval)(src); }

var m = run(`"use types";
(function() {
    function wrapadd(a: i32, b: i32): i32 { return a + b; }
    function wrapmul(a: i32, b: i32): i32 { return a * b; }
    function wrapsub(a: i32, b: i32): i32 { return a - b; }
    function sum(n: i32): i32 {
        let s: i32 = 0;
        for (let i: i32 = 0; i < n; i++) s = s + i;
        return s;
    }
    function fsum(n: i32): f64 {
        let s: f64 = 0;
        for (let i: i32 = 0; i < n; i++) s += i * 0.5;
        return s;
    }
    function lit(): i32 { let a: i32 = 2147483647; return a + 1; }
    function neglit(): i32 { let a: i32 = -2147483647; return a - 2; }
    function toi(x: f64): i32 { return x | 0; }
    function retmissing(): i32 { }
    function retcheck(x): i32 { return x; }
    function setint(x) { let a: i32 = 0; a = x; return a; }
    function incover(): i32 { let a: i32 = 2147483647; a++; return a; }
    function cmp(a: f64, b: f64): boolean { return a < b; }
    function cond(a: i32, b: i32): i32 { return a > b ? a - b : b - a; }
    function f64arr(n: i32): f64 {
        const a: Float64Array = new Float64Array(n);
        for (let i: i32 = 0; i < n; i++) a[i] = i * 1.5;
        let s: f64 = 0;
        for (let i: i32 = 0; i < n; i++) s += a[i];
        return s;
    }
    function f64oob(a: Float64Array, i: i32): f64 { return a[i]; }
    function i32arr(n: i32): i32 {
        const a: Int32Array = new Int32Array(n);
        for (let i: i32 = 0; i < n; i++) a[i] = i * 3;
        let s: i32 = 0;
        for (let i: i32 = 0; i < n; i++) s += a[i];
        return s;
    }
    function bits(a: i32, b: i32): i32 { return (a & b) | (a ^ b) << 1; }
    function mixed(a: i32, b: f64): f64 { return a + b * 2; }
    function untyped(a, b) { return a + b; }
    return { wrapadd, wrapmul, wrapsub, sum, fsum, lit, neglit, toi, retmissing, retcheck,
             setint, incover, cmp, cond, f64arr, f64oob, i32arr, bits, mixed, untyped };
})()`);

assert(m.wrapadd(2147483647, 1), -2147483648);
assert(m.wrapmul(65536, 65536), 0);
assert(m.wrapmul(46341, 46341), -2147479015);
assert(m.wrapsub(-2147483648, 1), 2147483647);
assert(m.sum(100), 4950);
assert(m.fsum(10), 22.5);
assert(m.lit(), -2147483648);
assert(m.neglit(), 2147483647);
assert(m.toi(3.7), 3);
assert(m.toi(-1.5), -1);
throws(function() { m.retmissing(); }, TypeError, "missing return value");
throws(function() { m.retcheck(1.5); }, TypeError, "f64 returned as i32");
assert(m.retcheck(7), 7);
throws(function() { m.setint(2147483648); }, TypeError, "out of range store");
assert(m.setint(5), 5);
throws(function() { m.incover(); }, TypeError, "i32 overflow on ++");
assert(m.cmp(1, 2), true);
assert(m.cmp(2, 1), false);
assert(m.cond(5, 3), 2);
assert(m.cond(3, 5), 2);
assert(m.f64arr(10), 67.5);
throws(function() { m.f64oob(new Float64Array(2), 2); }, RangeError, "typed array range");
assert(m.i32arr(10), 135);
assert(m.bits(12, 10), 12);
assert(m.mixed(3, 1.25), 5.5);
assert(m.untyped("a", 1), "a1");
throws(function() { m.wrapadd(1.5, 1); }, TypeError, "f64 passed as i32");
throws(function() { m.wrapadd("a", 1); }, TypeError, "string passed as i32");
assert(m.mixed(1, 2), 5);
print("direct types OK");
