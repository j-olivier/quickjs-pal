function assert(a, b, m) { if (a !== b) throw Error("assert " + (m||"") + ": " + a + " != " + b); }
class A { x() { try { delete super.x; } catch (e) { return e.constructor.name; } } }
assert(new A().x(), "ReferenceError", "delete super");
class P { #m = 5; static t(o) { return o?.#m; } }
assert(P.t(new P()), 5, "opt private");
assert(P.t(null), undefined, "opt private null");
assert(class { static s() { return 3; } }.s(), 3, "class postfix");
var a; [(a)] = [7]; assert(a, 7, "paren target");
var o = {}; [...o["k"]] = [1, 2]; assert(o.k.length, 2, "rest member");
class F { 0 = 'z'; static = 1; if = 2; 1.5 = 3; }
var f = new F(); assert(f[0] + f.static + f.if + f[1.5], "z123", "field names");
print("ok");
