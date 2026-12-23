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
/* new, array and object literals */
function Pt(x, y) { this.x = x; this.y = y; }
function lits(a, b) {
    var p = new Pt(a, b);
    var q = new Pt;
    var arr = [a, b, a + b, "s", [1, 2]];
    var o = { a: a, b, "c d": 3, e: { f: arr } };
    return p.x + p.y + (q.x === undefined ? 100 : 0) + arr.length + arr[2] + arr[4][1] + o.a + o.b + o["c d"] + o.e.f[3].length;
}
assert(lits(1, 2), 1 + 2 + 100 + 5 + 3 + 2 + 1 + 2 + 3 + 1);
function newchain() { return new Date(5).getTime() + new Array(3).length + [].length + [1,].length; }
assert(newchain(), 5 + 3 + 0 + 1);
function newmember() { var o = { C: Pt }; return new o.C(4, 5).y + new (o.C)(6, 7).x; }
assert(newmember(), 5 + 6);
function protokey() { var o = { __proto__: null, a: 1 }; return Object.getPrototypeOf(o) === null; }
assert(protokey(), true);
function dupkeys() { var o = { a: 1, a: 2 }; return o.a; }
assert(dupkeys(), 2);
/* this, switch, labels */
function usethis() { return this === undefined ? "u" : this.v; }
assert(usethis(), "u");
assert(usethis.call({ v: 7 }), 7);
function sw(x) {
    var r = "";
    switch (x) {
    case 1: r += "a";
    case 2: r += "b"; break;
    case 3: case 4: r += "c"; break;
    default: r += "d";
    case 5: r += "e";
    }
    return r;
}
assert(sw(1), "ab"); assert(sw(2), "b"); assert(sw(3), "c"); assert(sw(4), "c");
assert(sw(5), "e"); assert(sw(9), "de");
function sw2(x) { switch (x) { default: return "d"; case 1: return "one"; } }
assert(sw2(1), "one"); assert(sw2(2), "d");
function sw3(x) { switch (x) { case 1: return 1; } return 0; }
assert(sw3(1), 1); assert(sw3(2), 0);
function swloop() {
    var n = 0;
    for (var i = 0; i < 6; i++) {
        switch (i % 3) { case 0: continue; case 1: n += 10; break; default: n += 1; }
        n += 100;
    }
    return n;
}
assert(swloop(), 4 * 100 + 2 * 10 + 2 * 1);
function swlet(x) { switch (x) { case 1: let y = 5; return y; case 2: return 2; } }
assert(swlet(1), 5);
function labels() {
    var n = 0;
    outer: for (var i = 0; i < 4; i++) {
        for (var j = 0; j < 4; j++) {
            if (j == 2) continue outer;
            if (i == 3) break outer;
            n += 1;
        }
    }
    blk: { n += 100; if (n) break blk; n += 1000; }
    w: while (true) { do { break w; } while (true); }
    return n;
}
assert(labels(), 6 + 100);
function swnested(a, b) {
    switch (a) { case 1: switch (b) { case 1: return "11"; default: return "1x"; } case 2: return "2"; }
    return "none";
}
assert(swnested(1, 1), "11"); assert(swnested(1, 2), "1x"); assert(swnested(2, 0), "2"); assert(swnested(3, 0), "none");

/* try, catch, finally */
function tc1(x) { try { if (x) throw new Error("boom"); return "ok"; } catch (e) { return e.message; } }
assert(tc1(0), "ok"); assert(tc1(1), "boom");
function tc2(f) { var r = ""; try { r += "a"; f(); r += "b"; } catch (e) { r += "c" + e; } r += "d"; return r; }
assert(tc2(function () {}), "abd"); assert(tc2(function () { throw 5; }), "ac5d");
function tc3() { try { null.x; } catch { return "caught"; } }
assert(tc3(), "caught");
function tf1(f) { var r = ""; try { r += "t"; f(); } finally { r += "f"; } return r; }
assert(tf1(function () {}), "tf");
var tfthrown = false;
try { tf1(function () { throw 1; }); } catch (e) { tfthrown = e; }
assert(tfthrown, 1);
function tf2(x) {
    var log = [];
    try {
        try { log.push("a"); if (x) throw "e1"; log.push("b"); }
        catch (e) { log.push("c" + e); throw "e2"; }
        finally { log.push("f1"); }
    } catch (e) { log.push("o" + e); }
    finally { log.push("f2"); }
    return log.join(",");
}
assert(tf2(0), "a,b,f1,f2"); assert(tf2(1), "a,c" + "e1,f1,o" + "e2,f2");
function tl() {
    var n = 0;
    for (var i = 0; i < 6; i++) {
        try {
            if (i == 1) continue;
            if (i == 4) break;
            if (i == 2) throw i;
            n += 10;
        } catch (e) { n += 100; if (e == 2) continue; }
        n += 1;
    }
    return n;
}
assert(tl(), 10 + 1 + 100 + 10 + 1 + 0);
function tfu() { var n = 0; for (var i = 0; i < 3; i++) { try { n += 1; } finally { n += 10; } } return n; }
assert(tfu(), 33);
function trethrow() { try { try { throw 7; } finally { } } catch (e) { return e; } }
assert(trethrow(), 7);
function tcatchscope() { var e = "outer"; try { throw "inner"; } catch (e) { var g = e; } return e + g; }
assert(tcatchscope(), "outerinner");
function tdeep(n) { if (n == 0) throw "bottom"; try { return tdeep(n - 1); } catch (e) { return e + n; } }
assert(tdeep(3), "bottom1");

/* closures and nested functions */
function counter() { var n = 0; return function () { n++; return n; }; }
var c1 = counter(), c2 = counter();
assert(c1(), 1); assert(c1(), 2); assert(c2(), 1);
function hoisted(x) { return twice(x) + 1; function twice(y) { return y * 2; } }
assert(hoisted(5), 11);
function arrows(a) { var f = (x) => x + a, g = x => x * a; return f(1) + g(2); }
assert(arrows(3), 4 + 6);
function arrowthis() { var f = () => this.v; return f(); }
assert(arrowthis.call({ v: 9 }), 9);
function loopcap() {
    var fs = [];
    for (let i = 0; i < 3; i++) fs.push(function () { return i; });
    return fs[0]() + "," + fs[1]() + "," + fs[2]();
}
assert(loopcap(), "0,1,2");
function blockcap(n) {
    var fs = [];
    for (var k = 0; k < n; k++) { let j = k * 10; fs.push(() => j); }
    return fs.map(function (f) { return f(); }).join();
}
assert(blockcap(3), "0,10,20");
function breakcap() {
    var fs = [];
    for (let i = 0; i < 5; i++) { let q = i; fs.push(() => q); if (i == 2) break; }
    return fs.map(f => f()).join();
}
assert(breakcap(), "0,1,2");
function names() {
    var a = function () {}, b = () => 1, o = { m: function () {}, n: () => 2 }, c;
    c = function () {};
    return a.name + "|" + b.name + "|" + o.m.name + "|" + o.n.name + "|" + c.name + "|" + (function () {}).name;
}
assert(names(), "a|b|m|n|c|");
function namedexpr() { var f = function g() { return typeof g; }; return f(); }
assert(namedexpr(), "function");
function shared() { var x = 1; var inc = () => ++x, get = () => x; inc(); inc(); return get(); }
assert(shared(), 3);
function nested3(a) { return function (b) { return function (c) { return a + b + c; }; }; }
assert(nested3(1)(2)(3), 6);
function blockfn(x) { { function inner() { return x; } return inner(); } }
assert(blockfn(4), 4);
function swcap(x) { switch (x) { case 1: let z = 5; return () => z; } }
assert(swcap(1)(), 5);
function trycap() { try { let e = 3; return () => e; } catch (e) { } }
assert(trycap()(), 3);
function reassign() { var f = function () { return 1; }; f = function () { return 2; }; return f(); }
assert(reassign(), 2);

/* for-in and for-of */
function fo1(a) { var s = 0; for (var x of a) s += x; return s; }
assert(fo1([1, 2, 3, 4]), 10);
function fo2(a) { var s = ""; for (let x of a) s += x; return s; }
assert(fo2("héllo"), "héllo");
function fo3() { function* g() { yield 1; yield 2; yield 3; } var r = []; for (const v of g()) r.push(v * 2); return r.join(); }
assert(fo3(), "2,4,6");
var forlog = [];
function mkit(n) {
    var i = 0;
    return { [Symbol.iterator]() { return this; },
        next() { return i < n ? { value: i++, done: false } : { value: undefined, done: true }; },
        return() { forlog.push("ret"); return {}; } };
}
function fo4() { var s = 0; for (var v of mkit(10)) { if (v == 3) break; s += v; } return s; }
assert(fo4(), 3); assert(forlog.join(), "ret");
forlog = [];
function fo5() { var s = 0; for (var v of mkit(5)) { if (v % 2) continue; s += v; } return s; }
assert(fo5(), 6); assert(forlog.length, 0);
function fo6() { for (var v of mkit(5)) { if (v == 2) return v * 10; } return -1; }
assert(fo6(), 20); assert(forlog.join(), "ret");
forlog = [];
function fo7() {
    var r = [];
    outer: for (var a of mkit(3)) { for (var b of mkit(3)) { if (b == 1) continue outer; r.push(a + ":" + b); } }
    return r.join();
}
assert(fo7(), "0:0,1:0,2:0"); assert(forlog.length, 3);
forlog = [];
function fo8() { try { for (var v of mkit(5)) { if (v == 1) throw new Error("boom"); } } catch (e) { return e.message; } }
assert(fo8(), "boom"); assert(forlog.join(), "ret");
forlog = [];
function fo9() {
    var it = { [Symbol.iterator]() { return this; }, next() { throw new Error("nx"); }, return() { forlog.push("bad"); return {}; } };
    try { for (var v of it) { } } catch (e) { return e.message; }
}
assert(fo9(), "nx"); assert(forlog.length, 0);
function fo10() { var fs = []; for (let x of [1, 2, 3]) fs.push(() => x); return fs.map(f => f()).join(); }
assert(fo10(), "1,2,3");
function fo11() { var r = []; for (var i of [1, 2]) for (var j of [10, 20]) r.push(i + j); return r.join(); }
assert(fo11(), "11,21,12,22");
function fo12() { var r = []; var o = { a: 1, b: 2 }; for (var k in o) r.push(k); return r.join(); }
assert(fo12(), "a,b");
function fo13() { var P = function () { this.own = 1; }; P.prototype.inh = 2; var r = []; for (var k in new P()) r.push(k); return r.join(); }
assert(fo13(), "own,inh");
function fo14() { var o = { a: 1, b: 2, c: 3 }, r = []; for (var k in o) { delete o.b; r.push(k); } return r.join(); }
assert(fo14(), "a,c");
function fo15(o) { var n = 0; for (let k in o) { if (k == "x") break; n++; } return n; }
assert(fo15({ p: 1, q: 2, x: 3, y: 4 }), 2); assert(fo15(null), 0); assert(fo15("abc"), 3);
function fo16() { var k; var r = []; for (k in { u: 1, v: 2 }) r.push(k); return r.join() + k; }
assert(fo16(), "u,vv");
function fo17() { var r = []; for (var a of [1, 2, 3]) { try { if (a == 2) continue; r.push(a); } catch (e) { } } return r.join(); }
assert(fo17(), "1,3");
function fo18() { var r = []; for (var a of [1, 2, 3]) { try { if (a == 2) break; r.push(a); } catch (e) { } } return r.join(); }
assert(fo18(), "1");
function fo19() { for (var x of [1]) { try { return x; } catch (e) { } } }
assert(fo19(), 1);
function fo20() { try { for (var x of undefined) { } } catch (e) { return e instanceof TypeError; } }
assert(fo20(), true);
function fo21() { var r = []; for (const x of new Set([1, 2])) r.push(x); for (const [k, v] of new Map([[1, 2]])) r.push(k); return r.join(); }
assert(fo21(), "1,2,1");
forlog = [];
function fo22() { var it = { [Symbol.iterator]() { return this; }, next() { return { value: 1, done: false }; }, return() { throw new Error("close"); } };
    try { for (var v of it) { break; } } catch (e) { return e.message; } }
assert(fo22(), "close");
function fo23() { var it = { [Symbol.iterator]() { return this; }, next() { return { value: 1, done: false }; }, return() { throw new Error("close"); } };
    try { for (var v of it) { throw new Error("body"); } } catch (e) { return e.message; } }
assert(fo23(), "body");

/* template literals and regexps */
function tp1(a, b) { return `x${a}y${b}z`; }
assert(tp1(1, "q"), "x1yqz");
function tp2() { return ``; }
assert(tp2(), "");
function tp3(o) { return `${o}`; }
assert(tp3({ toString() { return "ts"; }, valueOf() { return 1; } }), "ts");
function tp4(a) { return `${a}${a}`; }
assert(tp4(2), "22");
function tp5(a) { return `a\n${a}\u0041${`in${a}ner`}`; }
assert(tp5(3), "a\n3Ain3ner");
function tp6() { try { return `${Symbol()}`; } catch (e) { return e instanceof TypeError; } }
assert(tp6(), true);
function tp7(a) { return `${a + 1}` + `${a * 2}`; }
assert(tp7(4), "58");
function re1(s) { return /a(b+)c/.exec(s)[1]; }
assert(re1("xabbbc"), "bbb");
function re2(s) { return s.replace(/o/g, "0"); }
assert(re2("foo boo"), "f00 b00");
function re3(a, b) { return a / b / 2; }
assert(re3(8, 2), 2);
function re4() { var r = /x/i; return r.test("X") && r.flags == "i"; }
assert(re4(), true);
function re5() { var a = 8; a /= 2; return a; }
assert(re5(), 4);
function re6() { return [/a/, /b/g].map(function (r) { return r.source + r.flags; }).join(); }
assert(re6(), "a,bg");

/* spread in arrays and calls */
function sp1(a, b) { return [1, ...a, 2, ...b, 3].join(); }
assert(sp1([5, 6], "xy"), "1,5,6,2,x,y,3");
function sp2(a) { return [...a].length; }
assert(sp2(new Set([1, 2, 3])), 3);
function sp3(a) { return Math.max(...a); }
assert(sp3([3, 9, 4]), 9);
function sp4(a) { return Math.max(1, 20, ...a, 7); }
assert(sp4([3, 9, 40]), 40);
function sp5(o, a) { return o.sum(...a); }
assert(sp5({ k: 10, sum(x, y) { return this.k + x + y; } }, [1, 2]), 13);
function sp6(f, a) { return f(...a, ...a); }
assert(sp6(function () { return arguments.length; }, [1, 2]), 4);
function sp7() { try { return [...5]; } catch (e) { return e instanceof TypeError; } }
assert(sp7(), true);
function sp8(a) { function* g() { yield* a; } return [...g(), 0].join(); }
assert(sp8([1, 2]), "1,2,0");
function sp9(a) { return [...a, ...a].length; }
assert(sp9([1, 2, 3]), 6);
function sp10(a) { return [...a.map(x => x * 2)].join("-"); }
assert(sp10([1, 2]), "2-4");
function sp11(o, a) { return o.v.sum(...a); }
assert(sp11({ v: { sum(x) { return x + 1; } } }, [4]), 5);
function sp12(s) { return String.fromCharCode(...[72, 105].concat(s)); }
assert(sp12([33]), "Hi!");

/* optional chaining and nullish coalescing */
function oc1(o) { return o?.a; }
assert(oc1({ a: 1 }), 1); assert(oc1(null), undefined); assert(oc1(undefined), undefined);
function oc2(o) { return o?.a.b.c; }
assert(oc2({ a: { b: { c: 7 } } }), 7); assert(oc2(null), undefined);
function oc3(o) { return o?.a?.b; }
assert(oc3({ a: { b: 3 } }), 3); assert(oc3({}), undefined); assert(oc3(null), undefined);
function oc4(o) { return o.f?.(5); }
assert(oc4({ f(x) { return x + 1; } }), 6); assert(oc4({}), undefined);
function oc5(o) { return o.f?.(); }
assert(oc5({ k: 4, f() { return this.k; } }), 4);
function oc6(o) { return o?.["x" + "y"]; }
assert(oc6({ xy: 9 }), 9); assert(oc6(null), undefined);
function oc7(o) { return o?.m(1).toString(); }
assert(oc7({ m(x) { return x + 1; } }), "2"); assert(oc7(null), undefined);
function oc8(f) { return f?.(1, 2); }
assert(oc8(function (a, b) { return a + b; }), 3); assert(oc8(undefined), undefined);
function oc9(o) { return (o?.a ?? "d") + "!"; }
assert(oc9(null), "d!"); assert(oc9({ a: 0 }), "0!"); assert(oc9({ a: null }), "d!");
function oc10(o, i) { return o?.[i]?.x; }
assert(oc10([{ x: 2 }], 0), 2); assert(oc10([], 0), undefined);
var ocside = 0;
function oc11(o) { return o?.a(ocside++); }
oc11(null); assert(ocside, 0);
function oc12(o) { return o?.a ? "y" : "n"; }
assert(oc12(null), "n"); assert(oc12({ a: 1 }), "y");
function oc13(o) { return o?.a + 1; }
assert(oc13(null), NaN); assert(oc13({ a: 1 }), 2);
function oc14(o) { return (o?.a).b; }
try { oc14(null); assert(false, true); } catch (e) { assert(e instanceof TypeError, true); }

/* destructuring */
function ds1(o) { var { a, b } = o; return a + b; }
assert(ds1({ a: 1, b: 2 }), 3);
function ds2(o) { const { a: x, b: y = 5, c = 7 } = o; return [x, y, c].join(); }
assert(ds2({ a: 1 }), "1,5,7"); assert(ds2({ a: 1, b: 2, c: null }), "1,2,");
function ds3(o) { let { a: { b: [p, q] } } = o; return p * q; }
assert(ds3({ a: { b: [3, 4] } }), 12);
function ds4(a) { let [x, , y = 9, ...r] = a; return [x, y, r.length].join(); }
assert(ds4([1, 2, undefined, 4, 5]), "1,9,2"); assert(ds4([1]), "1,9,0");
function ds5(a) { let [x, y] = a; return x + y; }
assert(ds5("hi"), "hi"); assert(ds5(new Set([1, 2])), 3);
function ds6(o) { const { a, ...rest } = o; return a + ":" + Object.keys(rest).join(); }
assert(ds6({ a: 1, b: 2, c: 3 }), "1:b,c");
function ds7(o, k) { const { [k]: v, ...rest } = o; return v + ":" + Object.keys(rest).join(); }
assert(ds7({ x: 1, y: 2 }, "x"), "1:y");
function ds8() { var a = 1, b = 2; [a, b] = [b, a]; return a + "," + b; }
assert(ds8(), "2,1");
function ds9() { var a, b; ({ a, b = 3 } = { a: 1 }); return a + b; }
assert(ds9(), 4);
function ds10(o) { try { var { a } = o; } catch (e) { return e instanceof TypeError; } }
assert(ds10(null), true); assert(ds10(undefined), true);
function ds11(it) { var [a] = it; return a; }
var dsclosed = 0;
var dsit = { [Symbol.iterator]() { return { next() { return { value: 1, done: false }; }, return() { dsclosed++; return {}; } }; } };
assert(ds11(dsit), 1); assert(dsclosed, 1);
function ds12(o) { var { f = () => 1 } = o; return f.name; }
assert(ds12({}), "f");
function ds13() { var a, b; var r = ([a, b] = [1, 2]); return r.length + a + b; }
assert(ds13(), 5);
function ds14() { let x = 1; let [y = x + 1] = []; return y; }
assert(ds14(), 2);
function ds15(o) { var { "a-b": v, 0: z } = o; return v + z; }
assert(ds15({ "a-b": 1, 0: 2 }), 3);
function ds16() { var fs = []; const [a, b] = [1, 2]; fs.push(() => a + b); return fs[0](); }
assert(ds16(), 3);
function ds17(m) { var r = []; for (const [k, v] of m) r.push(k + v); return r.join(); }
assert(ds17(new Map([[1, 2], [3, 4]])), "3,7");
function ds18() { var [a, [b, c], { d }] = [1, [2, 3], { d: 4 }]; return a + b + c + d; }
assert(ds18(), 10);
function ds19() { var [a = 1, b = a + 1] = [undefined, undefined]; return a + b; }
assert(ds19(), 3);

/* destructuring in for heads */
function fh1(m) { var r = []; for (const [k, v] of m) r.push(k + v); return r.join(); }
assert(fh1(new Map([[1, 2], [3, 4]])), "3,7");
function fh2(a) { var r = 0; for (var { x, y = 1 } of a) r += x * y; return r; }
assert(fh2([{ x: 2 }, { x: 3, y: 2 }]), 8);
function fh3(a) { var p, q, r = []; for ([p, q] of a) r.push(p - q); return r.join(); }
assert(fh3([[5, 1], [9, 4]]), "4,5");
function fh4(o) { var r = []; for (let [c, d] in o) r.push(c + d); return r.join(); }
assert(fh4({ ab: 1, cd: 2 }), "ab,cd");
function fh5(a) { var fs = []; for (let [i, j] of a) fs.push(() => i + j); return fs.map(f => f()).join(); }
assert(fh5([[1, 2], [3, 4]]), "3,7");
function fh6(a) { for (const [x] of a) { if (x > 1) return x; } return 0; }
assert(fh6([[1], [2], [3]]), 2);
function fh7(a) { var n = 0; for (const { v = (() => 5)() } of a) n += v; return n; }
assert(fh7([{}, { v: 1 }]), 6);
function fh8() { try { for (const [a] of [null]) ; } catch (e) { return e instanceof TypeError; } }
assert(fh8(), true);

/* default, rest and pattern parameters */
function pr1(a, b = 2) { return a + b; }
assert(pr1(1), 3); assert(pr1(1, 5), 6); assert(pr1(1, undefined), 3);
function pr2(a, ...r) { return a + ":" + r.length + ":" + r.join(); }
assert(pr2(1), "1:0:"); assert(pr2(1, 2, 3), "1:2:2,3");
function pr3({ x, y = 2 }, [p, q] = [7, 8]) { return x + y + p + q; }
assert(pr3({ x: 1 }), 18); assert(pr3({ x: 1, y: 1 }, [1, 1]), 4);
function pr4(a, b = a * 2, c = a + b) { return [a, b, c].join(); }
assert(pr4(1), "1,2,3"); assert(pr4(1, 5), "1,5,6");
function pr5(a = () => 1) { return a.name + a(); }
assert(pr5(), "a1");
function pr6(a = 1) { var b = a + 1; return () => a + b; }
assert(pr6()(), 3);
function pr8(...[x, y]) { return x + y; }
assert(pr8(1, 2, 3), 3);
function pr9([a, b], { c }) { return a + b + c; }
assert(pr9([1, 2], { c: 3 }), 6);
function pr10(x = (() => { throw new Error("no"); })()) { return x; }
assert(pr10(3), 3);
var pr11 = (a, b = 2, ...c) => a + b + c.length;
assert(pr11(1), 3); assert(pr11(1, 1, 1, 1), 4);
function pr12(a = b, b = 1) { return a; }
try { pr12(); assert(false); } catch (e) { assert(e instanceof ReferenceError, true); }
function pr13(a = 1) { return arguments.length; }
assert(pr13(), 0);
function pr14({ a, b } = { a: 1, b: 2 }) { var f = () => a + b; return f(); }
assert(pr14(), 3);
function pr15(a, b = 1) { var a; return a; }
assert(pr15(4), 4);

/* compound assignment, increments and logical assignment on elements and fields */
function ix1() { var a = [1, 2]; a[0] += 5; a[1]++; ++a[1]; a[0] <<= 1; return a.join(); }
assert(ix1(), "12,4");
function ix2() { var a = [5], r = a[0]++; return r + ":" + a[0]; }
assert(ix2(), "5:6");
function ix3() { var o = { n: null, z: 0, s: "x" }; o.n ??= 7; o.z ||= 8; o.s &&= "y"; return [o.n, o.z, o.s].join(); }
assert(ix3(), "7,8,y");
function ix4() { var a = [null, 0, 1], r = []; a[0] ??= 2; a[1] ||= 3; a[2] &&= 4; r.push(a[0] ??= 9, a[1] ||= 9, a[2] &&= 5); return a.join() + "|" + r.join(); }
assert(ix4(), "2,3,5|2,3,5");
function ix5() { var x = null, y = 1, z = 0; x ??= 5; y &&= 6; z ||= 7; return [x, y, z].join(); }
assert(ix5(), "5,6,7");
function ix6() { var c = 0; var o = { get v() { c++; return 1; }, set v(x) { c += 10; } }; o.v ||= 2; o.v &&= 3; return c; }
assert(ix6(), 12);
function ix7() { var f; f ??= function () {}; var g = null; g ??= () => 1; return f.name + g.name; }
assert(ix7(), "fg");
function ix8() { var i = 0, a = [1, 2, 3]; a[i++] += 10; return a.join() + i; }
assert(ix8(), "11,2,31");
function ix9() { var m = { k: [1] }; m.k[0] **= 2; m["k"][0] -= 1; return m.k[0]; }
assert(ix9(), 0);

function ol1(k, o) { var a = { m() { return 1; }, get g() { return 2; }, set g(v) { this._v = v; }, 7: 'seven', [k]: 5, ['x' + k]: 6, 'q r'() { return 3; }, ...o, __proto__: { inh: 9 }, z: 1 }; a.g = 4; return [a.m(), a.g, a._v, a[7], a.k1, a.xk1, a['q r'](), a.w, a.inh, Object.keys(a).join()].join(); }
assert(ol1('k1', { w: 8 }), '1,2,4,seven,5,6,3,8,9,7,m,g,k1,xk1,q r,w,z,_v');
function ol2() { var d = Object.getOwnPropertyDescriptor({ m() {} }, 'm'); return d.enumerable + ',' + d.writable + ',' + d.configurable; }
assert(ol2(), 'true,true,true');
function ol3() { var o = { 1.5: 'a', get 2() { return 'b'; } }; return o[1.5] + o[2]; }
assert(ol3(), 'ab');
function ol4(s) { return { ...s, ...null, ...'hi' }; }
assert(JSON.stringify(ol4({ a: 1 })), '{"0":"h","1":"i","a":1}');

function ar1() { 'use strict'; return arguments.length + ':' + Array.prototype.join.call(arguments, '-'); }
assert(ar1(1, 2, 3), '3:1-2-3');
function ar2(a, b) { 'use strict'; var f = () => arguments[0]; a = 9; return f() + ',' + arguments[0]; }
assert(ar2(1, 2), '1,1');
function nt1() { 'use strict'; return new.target === undefined ? 'call' : 'new'; }
assert(nt1() + (new nt1() instanceof nt1 ? 'N' : 'n'), 'callN');
function nt2() { 'use strict'; return typeof new.target; }
assert(nt2(), 'undefined');
var fe1 = function fact(n) { 'use strict'; return n <= 1 ? 1 : n * fact(n - 1); };
assert(fe1(5), 120);
var fe2 = function me() { 'use strict'; try { me = 1; } catch (e) { return e.name; } };
assert(fe2(), 'TypeError');

function de1(o, k) { var r = [delete o.a, delete o['b'], delete o[k], delete o.nope, delete 1, delete de1.zz]; return r.join() + ':' + Object.keys(o).join(); }
assert(de1({ a: 1, b: 2, c: 3, d: 4 }, 'c'), 'true,true,true,true,true,true:d');
function de2(o) { return delete o.x; }
var tr = ''; try { de2(Object.freeze({ x: 1 })); } catch (e) { tr = e.name; }
assert(tr, 'TypeError');
function de3(o) { return delete o?.a; }
assert(de3(null), true); assert(de3({ a: 1 }), true);
function de4(a) { delete a[1]; return a.length + ',' + (1 in a); }
assert(de4([1, 2, 3]), '3,false');

function ah1(x) { return [[,], [1,,2], [,,x], [x,,], [,x,,3,,]].map(a => a.length + ':' + Object.keys(a).join('/')).join(' '); }
assert(ah1(5), '1: 3:0/2 3:2 2:0 5:1/3');
function ah2() { var a = [1, , 3]; return (1 in a) + ',' + a.length; }
assert(ah2(), 'false,3');
function bg1(x) { return 12345678901234567890123n + x + 5n; }
assert(bg1(1n), 12345678901234567890129n);
assert(typeof bg1(0n), 'bigint');

function ns1(a) { function P(x, y, z) { this.s = [x, y, z].join(); } return new P(...a).s + '|' + new P(0, ...a, 9).s + '|' + new Array(...a).length; }
assert(ns1([1, 2]), '1,2,|0,1,2|2');
function ns2() { class B { constructor(...r) { this.n = r.length; } } return new B(...[1, 2, 3]).n; }
assert(ns2(), 3);

print("direct OK");
