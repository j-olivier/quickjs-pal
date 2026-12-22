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
