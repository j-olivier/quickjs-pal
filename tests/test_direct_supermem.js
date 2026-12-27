const out = [];
class A { get x() { return "ax"; } set y(v) { out.push("sety" + v); } m() { return "am"; } }
class B extends A {
    constructor() { super(); out.push(super.x, super.m()); super.y = 3; const f = () => super.x; out.push(f()); }
}
new B;
class C extends A { m() { const f = () => () => super.m(); return f()(); } }
out.push(new C().m());
var ob = { __proto__: { z() { return "pz"; } }, z() { return (() => super.z())(); } };
out.push(ob.z());
const s = out.join("|");
if (s !== "ax|am|sety3|ax|am|pz") throw Error("supermem: " + s);
print("supermem OK");
