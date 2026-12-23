"use strict";
var log = [];
class G extends Object { constructor() { } }
function f() {
    class A {
        constructor(x) { this.x = x; }
        get v() { return this.x * 2; }
        set v(n) { this.x = n; }
        inc() { return ++this.x; }
        static make(n) { return new A(n); }
        static get tag() { return "A"; }
        *gen() { yield this.x; yield this.x + 1; }
        async am() { return this.x; }
        ["comp" + 1]() { return "c1"; }
        static ["s" + 2]() { return "s2"; }
        "str name"() { return "sn"; }
    }
    class B extends A {
        constructor() { super(10); }
        inc() { return super.inc() + 100; }
        who() { return B.tag + A.tag; }
    }
    class C {}
    class D extends C { m() { return 1; } }
    var a = A.make(3), b = new B();
    log.push(a.v, (a.v = 7, a.x), a.inc(), A.tag, [...a.gen()].join(""), a.comp1(), A.s2(), a["str name"]());
    log.push(b.x, b.inc(), b.who(), b instanceof A, new D().m(), new C() instanceof C);
    log.push(typeof A, A.name, B.name, Object.getPrototypeOf(B) === A, A.prototype.constructor === A);
    try { A(); } catch (e) { log.push(e instanceof TypeError); }
    var order = [];
    class E { static s() { return E.name; } m() { return typeof E; } }
    log.push(E.s(), new E().m());
    try { new G(); } catch (e) { log.push("ctor" + (e instanceof ReferenceError)); }
    return log;
}
var got = f().join("|");
if (got !== "6|7|8|A|89|c1|s2|sn|10|111|AA|true|1|true|function|A|B|true|true|true|E|function|ctortrue") throw new Error("direct class: " + got);
