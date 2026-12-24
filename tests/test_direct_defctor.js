var log = [];
function print() { log.push(Array.prototype.join.call(arguments, " ")); }
class A { x = 1; }
class B extends A { y = 2; }
class C extends B {}
class D { }
var c = new C(), d = new D();
print(c.x, c.y, Object.keys(c), d instanceof D);
class E extends Array {}
var e = new E(3); print(e.length, e instanceof E);
try { C() } catch (x) { print(x.name) }
class F extends A { constructor(...a) { super(...a); } }
print(new F().x);
if (log.join("|") !== "1 2 x,y true|3 true|TypeError|1") throw Error("defctor mismatch: " + log.join("|"));
