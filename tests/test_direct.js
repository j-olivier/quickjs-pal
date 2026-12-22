/* Functions the compiler can emit as register code directly (QJS_DIRECT=2
   makes every strict function eligible). Each value is checked against the
   expected result, so the test passes in every mode. */
"use strict";

function assert(a, b, msg) {
    if (a !== b && !(a !== a && b !== b))
        throw Error("assertion failed: " + (msg || "") + " got " + String(a) + " expected " + String(b));
}

function arith(a, b) { return a + b * 2 - (a % 3) + (a << 2) + (b >> 1) + (a | b) + (a & b) + (a ^ b); }
assert(arith(7, 5), 7 + 10 - 1 + 28 + 2 + 7 + 5 + 2, "arith");

function cmp(a, b) { return [a < b, a <= b, a > b, a >= b, a == b, a != b, a === b, a !== b].join(); }
assert(cmp(1, 2), "true,true,false,false,false,true,false,true", "cmp");
assert(cmp("1", 1), "false,true,false,true,true,false,false,true", "cmp loose");

function logic(a, b) { return (a && b) + "|" + (a || b) + "|" + (a ?? b) + "|" + !a; }
assert(logic(0, 5), "0|5|0|true", "logic");
assert(logic(null, 5), "null|5|5|true", "logic null");
assert(logic(3, 5), "5|3|3|false", "logic truthy");

function cond(x) { return x > 0 ? "pos" : x < 0 ? "neg" : "zero"; }
assert(cond(3) + cond(-1) + cond(0), "posnegzero", "cond");

function loops(n) {
    let s = 0;
    for (let i = 0; i < n; i++) { if (i % 2) continue; s += i; }
    let j = 0;
    while (j < n) { j++; if (j > 5) break; }
    let k = 0;
    do { k += 2; } while (k < 7);
    return s + "," + j + "," + k;
}
assert(loops(10), "20,6,8", "loops");

function scopes(n) {
    let a = 1;
    { let a = 2; { let a = 3; n += a; } n += a; }
    if (n) { let a = 10; n += a; }
    return n + a;
}
assert(scopes(0), 3 + 2 + 10 + 1, "scopes");

function tdz() {
    try { x; } catch (e) { return e instanceof ReferenceError; }
    let x = 1;
    return false;
}
/* a function with try is not emitted directly, this checks the fallback */
assert(tdz(), true, "tdz");

function tdz2(f) { if (f) { return y; } let y = 1; return y; }
let thrown = false;
try { tdz2(true); } catch (e) { thrown = e instanceof ReferenceError; }
assert(thrown, true, "tdz read before init");

function incdec(a) { let x = a; let r = x++ + ++x + x-- + --x; return r + "," + x; }
assert(incdec(5), (5 + 7 + 7 + 5) + ",5", "incdec");

function members(o) { o.a = 1; o.b = o.a + 1; o.b += 5; o.c = o.b++; o["d"] = o.c; return JSON.stringify(o); }
assert(members({}), '{"a":1,"b":8,"c":7,"d":7}', "members");

function methods(o) { return o.f(1, 2) + o["g"](3); }
assert(methods({ f(a, b) { return a + b + (this === undefined ? 100 : 0); }, g(x) { return x * 2 + (this ? 0 : 1000); } }), 3 + 6, "methods");

function calls(f, g) { return f(1) + g(f(2), 3); }
assert(calls(x => x + 1, (a, b) => a * b), 2 + 9, "calls");

function typeofs(x) { return typeof x + typeof undeclared_name_xyz + typeof typeofs; }
assert(typeofs(1), "numberundefinedfunction", "typeof");

function globals() { globalThis.__dg = 1; __dg += 4; return __dg; }
assert(globals(), 5, "globals");

function strictGlobal() { try { notDeclaredAnywhere = 1; } catch (e) { return "throws"; } return "no"; }
assert(strictGlobal(), "throws", "strict global write");

function sequence(a) { let r = (a++, a++, a); return r; }
assert(sequence(1), 3, "comma");

function compound(a) { a += 1; a -= 3; a *= 4; a /= 2; a %= 7; a **= 2; a <<= 2; a >>= 1; a >>>= 0; a |= 1; a &= 255; a ^= 3; return a; }
assert(compound(10), (() => { let a = 10; a += 1; a -= 3; a *= 4; a /= 2; a %= 7; a **= 2; a <<= 2; a >>= 1; a >>>= 0; a |= 1; a &= 255; a ^= 3; return a; })(), "compound");

function voidnot(a) { return [void a, !a, -a, +a, ~a].join(); }
assert(voidnot(3), ",false,-3,3,-4", "unary");

function strs(a) { return "x" + a + 'y' + 1.5 + 2; }
assert(strs("-"), "x-y1.52", "strings");

function constfn() { const c = 3; let s = 0; for (let i = 0; i < c; i++) s += c; return s; }
assert(constfn(), 9, "const");

function instin(o) { return (o instanceof Object) + "," + ("a" in o); }
assert(instin({ a: 1 }), "true,true", "instanceof in");

function early(a) { if (a) return "yes"; return; }
assert(early(1), "yes", "return in if");
assert(early(0), undefined, "return void");

function thrower(a) { if (a) throw new Error("boom"); return 1; }
let msg = "";
try { thrower(1); } catch (e) { msg = e.message; }
assert(msg, "boom", "throw");

function deep(n) { let s = 0; for (let i = 0; i < n; i++) for (let j = 0; j < n; j++) s += i * j; return s; }
assert(deep(10), 2025, "nested loops");

function varhoist(a) { var r = 0; if (a) { var q = 5; r = q; } return r + (q === undefined ? 100 : q); }
assert(varhoist(1), 10, "var");
assert(varhoist(0), 100, "var undefined");

function ret0() { return 0; }
assert(ret0(), 0, "ret0");
print("direct OK");
