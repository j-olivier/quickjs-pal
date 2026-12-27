/* Sloppy mode functions: this coercion, implicit globals, hoisted block functions
   and the mapped arguments object, checked in every QJS_DIRECT / QJS_VMOPT mode. */
function assert(a, b, m) { if (a !== b) throw Error("assertion failed: " + a + " !== " + b + (m ? " " + m : "")); }

function s1() { return typeof this; }
assert(s1(), 'object');
assert(s1.call(5), 'object');
function s2() { sloppyGlobal1 = 7; return sloppyGlobal1; }
assert(s2(), 7);
assert(globalThis.sloppyGlobal1, 7);
function s3(a) { arguments[0] = 9; return a; }
assert(s3(1), 9);
function s4(a, b) { a = 5; return arguments[0] + arguments.length; }
assert(s4(1), 6);
function s5(x) { if (x) { function inner() { return 1; } } return typeof inner; }
assert(s5(true), 'function');
assert(s5(false), 'undefined');
function s6() { var r = []; for (var i = 0; i < 3; i++) { try { if (i == 1) throw i; r.push(i); } catch (e) { r.push('c' + e); } } return r.join(); }
assert(s6(), '0,c1,2');
function s7(o) { delete o.a; return o.a === undefined && 'a' in o === false; }
assert(s7({ a: 1 }), true);
print("direct sloppy OK");
