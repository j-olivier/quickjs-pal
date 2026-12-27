/* typed registers in the register VM: results must match the stack VM */
function assert(actual, expected, message) {
    if (Object.is(actual, expected))
        return;
    throw Error("assertion failed: got |" + actual + "|, expected |" + expected + "|" +
                (message ? " (" + message + ")" : ""));
}
function throws(type, f, message) {
    try { f(); } catch (e) {
        if (!(e instanceof type))
            throw Error("wrong exception " + e + " (" + message + ")");
        return;
    }
    throw Error("no exception (" + message + ")");
}
function run(src) { return (0, eval)(src); }

var t = run(`"use types";
(function() {
    function add(a: i32, b: i32): i32 { return a + b; }
    function sum(n: i32): i32 {
        let s: i32 = 0;
        for (let i: i32 = 0; i < n; i++) s = s + i;
        return s;
    }
    function fsum(n: i32): f64 {
        let s: f64 = 0.5;
        for (let i: i32 = 0; i < n; i++) s = s + i * 0.5;
        return s;
    }
    function wrap(n: i32): i32 {
        let x: i32 = 2147483647;
        x = x + n;
        return x;
    }
    function mix(a: i32, b: f64): f64 { return a + b * 2; }
    function tdz(): i32 { x = 1; let x: i32 = 2; return x; }
    function twice(a: i32): i32 { let r: i32 = a; r = r + a; r = r * 3; return r - a; }
    function branch(a: i32, b: i32): i32 {
        let r: i32 = 0;
        if (a > b) r = a - b; else r = b - a;
        return r + 1;
    }
    function keep(a: i32): i32 { let b: i32 = a; b = b + 1; return a + b; }
    function fcmp(a: f64, b: f64): i32 {
        let r: i32 = 0;
        if (a < b) r = r + 1;
        if (a <= b) r = r + 2;
        if (a > b) r = r + 4;
        if (a >= b) r = r + 8;
        if (!(a < b)) r = r + 16;
        if (!(a >= b)) r = r + 32;
        return r;
    }
    function icmp(a: i32, b: i32): i32 {
        let r: i32 = 0;
        if (a < b) r = r + 1;
        if (a <= b) r = r + 2;
        if (a > b) r = r + 4;
        if (a >= b) r = r + 8;
        if (!(a < b)) r = r + 16;
        return r;
    }
    function farith(a: f64, b: f64): f64 {
        let x: f64 = a * b + a / b - a;
        x = x - b * 0.5;
        return x;
    }
    function fstep(n: i32): f64 {
        let s: f64 = 0;
        for (let x: f64 = 0; x < n; x = x + 1.5) s = s + x;
        return s;
    }
    function incmax(a: i32): i32 { let x: i32 = a; x++; return x; }
    function decmin(a: i32): i32 { let x: i32 = a; --x; return x; }
    function count(n: i32): i32 {
        let c: i32 = 0;
        for (let i: i32 = n; i > 0; i--) c++;
        return c;
    }
    return { add, sum, fsum, wrap, mix, tdz, twice, branch, keep, fcmp, icmp, farith, fstep, incmax, decmin, count };
})()`);

assert(t.add(2, 3), 5);
assert(t.add(2147483647, 1), -2147483648, "add wraps");
assert(t.sum(10), 45);
assert(t.sum(0), 0);
assert(t.sum(100000), 704982704, "sum wraps");
assert(t.fsum(10), 23);
assert(t.wrap(1), -2147483648, "local wraps");
assert(t.mix(3, 1.5), 6);
assert(t.twice(5), 25);
assert(t.branch(7, 3), 5);
assert(t.branch(3, 7), 5);
assert(t.keep(4), 9);
throws(ReferenceError, t.tdz, "tdz");
assert(t.fcmp(1, 2), 1 + 2 + 32, "f64 lt");
assert(t.fcmp(2, 2), 2 + 8 + 16, "f64 eq");
assert(t.fcmp(3, 2), 4 + 8 + 16, "f64 gt");
assert(t.fcmp(NaN, 2), 16 + 32, "f64 nan left");
assert(t.fcmp(2, NaN), 16 + 32, "f64 nan right");
assert(t.icmp(1, 2), 1 + 2, "i32 lt");
assert(t.icmp(2, 2), 2 + 8 + 16, "i32 eq");
assert(t.icmp(3, 2), 4 + 8 + 16, "i32 gt");
assert(t.icmp(-2147483648, 2147483647), 1 + 2, "i32 extremes");
assert(t.farith(3, 2), 6 + 1.5 - 3 - 1, "f64 arithmetic");
assert(t.farith(1, 0), Infinity, "f64 divide by zero");
assert(t.fstep(5), 0 + 1.5 + 3 + 4.5, "f64 loop counter");
assert(t.count(1000), 1000, "count down");
assert(t.incmax(5), 6);
throws(TypeError, function() { t.incmax(2147483647); }, "inc overflow");
throws(TypeError, function() { t.decmin(-2147483648); }, "dec overflow");
assert(t.decmin(0), -1);
throws(TypeError, function() { t.add("a", 1); }, "string argument");
throws(TypeError, function() { t.add(1.5, 1); }, "fractional argument");
assert(t.add(3.0, 4), 7, "integral float argument");
throws(TypeError, function() { t.sum(undefined); }, "undefined argument");
console.log("typepass OK");
