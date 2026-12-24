var srcs = [
 "var a = 1; let b = 2; const c = 3; function f(x) { return x + a + b + c; } var r = f(10); if (r > 5) { r + 1; } else { 0; }",
 "var r=0; for (var i = 0; i < 3; i++) { r += i; } r",
 "1; try { 2; } finally { 3; }",
 "1; try { throw 1 } catch (e) { 4 } finally { 3; }",
 "9; do { 5; break; } while (0)",
 "9; while (0) { 5 }",
 "9; switch (1) { case 1: 7; break; default: 8 }",
 "9; if (1) ;",
 "9; with ({q:6}) { q }",
 "function g() { return h(); } function h() { return 42 } g()",
 "let z = 5; z++; z",
 "typeof undefinedname",
 "x1 = 4; x1 + 1",
 "var o = {a:1}; o.a = 5; o",
 "for (var k in {a:1,b:2}) { k }",
 "L: { 3; break L; }",
 "class A { constructor(){ this.v = 1 } } new A().v",
 "this === globalThis",
 "const q9 = 1; q9 = 2",
 "let dd = dd + 1",
 "'use strict'; var s1 = 3; s1 * 2",
 "var fn = function() { return 7 }; fn()",
 "function dup() { return 1 } function dup() { return 2 } dup()",
 "1+1;;;",
 "",
];
var out = [];
for (var s of srcs) { try { out.push(String(std.evalScript(s))); } catch (e) { out.push('E:' + e.name); } }
var expected = "17|3|2|4|5|undefined|7|undefined|6|42|6|undefined|5|[object Object]|b|3|1|true|E:TypeError|E:ReferenceError|6|7|2|2|undefined";
if (out.join('|') !== expected) throw Error("toplevel mismatch:\n" + out.join('|') + "\n" + expected);
