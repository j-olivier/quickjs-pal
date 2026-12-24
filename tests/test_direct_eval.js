// direct eval calls and eval code compiled by direct emission
var out = [];
function f1() { var loc = 1; return eval("loc + 1"); }
function f2() { eval("var nv = 5; function nf() { return nv }"); return nv + nf(); }
function f3() { 'use strict'; eval("var sv = 5"); return typeof sv; }
function f4(a) { return eval("a * 2"); }
function f5() { let l = 3; { let l = 4; return eval("l"); } }
function f6() { return eval("var z = 1; 7; z"); }
function f7() { var x = 1; eval("x = 2"); return x; }
function f8() { return eval("(function(){ return typeof loc2 })()") }
var gl = 9; function f9() { return eval("gl + 1") }
for (var f of [f1,f2,f3,f4,f5,f6,f7,f8,f9]) { try { out.push(String(f(21))); } catch (e) { out.push('E:' + e.name); } }
out.push(String(eval("var topv = 3; topv + 1")), typeof topv);
if (out.join("|") !== "2|10|undefined|42|4|1|2|undefined|10|4|number") throw Error("eval A: " + out.join("|"));
{ let out2 = out; }
var outb = [];
function g1() { var a = 1; var f = function() { return eval("a + 1"); }; return f(); }
function g2() { var o = { v: 3, m() { return eval("this.v") } }; return o.m(); }
function g3() { return eval("arguments.length"); }
function g4(...r) { return eval.apply(null, ["1+1"]) + eval(...["2+2"]); }
function g5() { var s = 0; for (var i = 0; i < 3; i++) { s += eval("i * 2"); } return s; }
function g6() { return (() => eval("this === undefined || this === globalThis"))(); }
function g7() { 'use strict'; var q = 4; return eval("q * q"); }
function g8() { var x = 'outer'; { let x = 'inner'; return eval("(() => x)()"); } }
function g9() { eval("var late = 8"); return late; }
function g10() { var e = eval; var v = 'local'; return e("typeof v"); }
function g11() { return eval(); }
function g12() { return eval("eval('3+4')"); }
function g13() { try { return eval("throw 5"); } catch (e) { return 'c' + e; } finally { outb.push('fin'); } }
function g14() { let k = 1; eval("k = 7"); return k; }
function g15() { return eval("new.target === undefined"); }
class K { m() { return eval("super.toString === Object.prototype.toString"); } constructor() { this.z = eval("1+2"); } }
for (var f of [g1,g2,g3,g4,g5,g6,g7,g8,g9,g10,g11,g12,g13,g14,g15, () => new K().z, () => new K().m()]) { try { outb.push(String(f(1, 2))); } catch (e) { outb.push('E:' + e.name); } }
if (outb.join("|") !== "2|3|2|6|6|true|16|inner|8|undefined|undefined|7|fin|c5|7|true|3|true") throw Error("eval B: " + outb.join("|"));
var x = 'g';
function a() { var x = "l"; return (eval)("x"); }
function b() { var x = "l"; return (0, eval)("x"); }
function c() { var x = "l"; return (1 ? eval : 0)("x"); }
function d() { var x = "l"; var e = eval; return e("x"); }
{ let r = [a(), b(), c(), d()].join(); if (r !== 'l,g,g,g') throw Error('paren eval: ' + r); }
