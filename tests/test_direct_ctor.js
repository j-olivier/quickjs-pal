"use strict";
function t(f) { try { return f(); } catch (e) { return e.constructor.name; } }
class A {
    x = 1;
    #p = 2;
    constructor(a) { this.a = a; this.q = this.#p + this.x; }
}
class B extends A {
    y = 3;
    constructor(a) { super(a + 1); this.b = a; }
}
class C extends A {
    constructor() { const f = () => super(5); f(); return; }
}
class D extends A {
    constructor(m) {
        if (m == 1) return { custom: 1 };
        if (m == 2) return 7;
        if (m == 3) { this.z = 1; }
        if (m == 4) { super(1); super(2); }
        if (m == 5) return undefined;
        super(m);
    }
}
class E extends A {
    constructor() { try { return super(1), 5; } finally { this.f = 1; } }
}
class F extends A { constructor() { super(1); return this; } }
class G extends A { constructor() { const o = () => this; super(1); this.g = o() === this; } }
class H { constructor() { return [1]; } }
class I extends A { }
class J { constructor(a = 5, ...r) { this.v = a + r.length; if (new.target === J) this.t = 1; } }
class K extends J { constructor() { super(); this.w = new.target === K; } }
class L extends A { constructor() { super(...[9]); } }
const out = [];
const b = new B(1), c = new C();
out.push(JSON.stringify(b), JSON.stringify(c));
out.push(JSON.stringify(new D(0)), JSON.stringify(new D(1)), t(() => new D(2)), t(() => new D(3)), t(() => new D(4)), t(() => new D(5)));
out.push(t(() => new E()), JSON.stringify(new F()), JSON.stringify(new G()), JSON.stringify(new H()), JSON.stringify(new I()));
out.push(JSON.stringify(new J()), JSON.stringify(new K()), JSON.stringify(new L()));
out.push(t(() => A(1)), t(() => B(1)));
const s = out.join("|");
if (s !== "{\"x\":1,\"a\":2,\"q\":3,\"y\":3,\"b\":1}|{\"x\":1,\"a\":5,\"q\":3}|{\"x\":1,\"a\":0,\"q\":3}|{\"custom\":1}|TypeError|ReferenceError|ReferenceError|ReferenceError|TypeError|{\"x\":1,\"a\":1,\"q\":3}|{\"x\":1,\"a\":1,\"q\":3,\"g\":true}|[1]|{\"x\":1,\"q\":3}|{\"v\":5,\"t\":1}|{\"v\":5,\"w\":true}|{\"x\":1,\"a\":9,\"q\":3}|TypeError|TypeError") throw new Error("got " + s);
