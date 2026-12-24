"use strict";
class A {
    constructor() { this.v = 3; }
    m(x) { return "A.m" + x + this.v; }
    get g() { return this.v * 2; }
    set g(x) { this.v = x; }
    static sm() { return "A.sm"; }
}
A.prototype.k = 11;
class B extends A {
    m(x) { return "B>" + super.m(x + 1); }
    get g() { return super.g + 1; }
    set g(x) { super.g = x + 100; }
    idx() { const n = "m"; return super[n](5) + super["k"]; }
    put() { super.z = 5; return this.z + "," + Object.hasOwn(this, "z"); }
    comp() { super.k += 4; return this.k + "," + A.prototype.k; }
    static sm() { return "B>" + super.sm(); }
    miss() { return typeof super.nope; }
    chain() { return super.m.name + super.k.toFixed(1); }
}
const o = { __proto__: { p() { return "P"; } }, p() { return "o" + super.p(); } };
const b = new B();
const out = [b.m(1), b.g, (b.g = 7, b.v), b.idx(), b.put(), b.comp(), B.sm(), b.miss(), b.chain(), o.p()];
const s = out.join("|");
if (s !== "B>A.m23|7|107|A.m510711|5,true|15,11|B>A.sm|undefined|m11.0|oP") throw new Error("got " + s);
