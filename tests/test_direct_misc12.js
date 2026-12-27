var a = { b() { return this.c; }, c: 42, k: function () { return this === a; } };
var r = [];
r.push((a?.b)(), (a.b)?.(), (a?.b)?.(), (a?.["b"])(), (a?.k)(), (a?.k)?.());
var n = null;
try { (n?.b)(); } catch (e) { r.push(e.name); }
r.push((n?.b)?.() === undefined);
if (r.join() !== "42,42,42,42,true,true,TypeError,true") throw Error(r.join());
class A { 1n() { return "b"; } }
if (typeof new A()[1] !== "function") throw Error("bigint method");
print("ok");
