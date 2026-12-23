"use strict";
var log = [];
function f() {
    class A {
        #p = 1;
        static #sp = 2;
        #q;
        #m() { return this.#p + 10; }
        static #sm() { return A.#sp + 20; }
        get #g() { return this.#p * 3; }
        set #g(v) { this.#p = v; }
        static get #sg() { return "sg"; }
        run() { this.#g = 5; return [this.#p, this.#m(), A.#sm(), this.#g, A.#sg, this.#q, #p in this].join(","); }
        static has(o) { return #m in o; }
    }
    class B { #only() { return "o"; } call() { return this.#only(); } }
    class C { static #x = 1; static get() { return C.#x; } }
    var a = new A();
    log.push(a.run(), A.has(a), A.has({}), new B().call(), C.get());
    try { A.prototype.run.call({}); } catch (e) { log.push(e instanceof TypeError); }
    return log;
}
var got = f().join("|");
if (got !== "5,15,22,15,sg,,true|true|false|o|1|true") throw new Error("direct private: " + got);
