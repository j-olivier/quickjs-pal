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
console.log("typecheck OK");
