"use strict";
class A {
    #f = 1;
    static #s = 10;
    #m() { return this.#f + 100; }
    get #g() { return this.#f * 2; }
    set #g(v) { this.#f = v + 1; }
    get #ro() { return 7; }
    set #wo(v) { this.#f = v; }
    static #sm() { return A.#s + 1; }
    static is(o) { return #f in o; }
    run() {
        let r = [];
        r.push(this.#f);
        this.#f = 5;
        r.push(this.#f);
        this.#f += 3;
        r.push(this.#f);
        r.push(this.#f++);
        r.push(++this.#f);
        r.push(this.#m());
        r.push(this.#g);
        this.#g = 20;
        r.push(this.#f);
        this.#g += 1;
        r.push(this.#f);
        r.push(this.#ro);
        this.#wo = 9;
        r.push(this.#f);
        this.#f ||= 4;
        this.#f &&= 6;
        r.push(this.#f);
        r.push(A.#s, A.#sm());
        A.#s++;
        r.push(A.#s);
        return r.join(",");
    }
    bad1() { this.#m = 1; }
    bad2() { return this.#wo; }
    bad3() { this.#ro = 1; }
}
function t(f) { try { return f(); } catch (e) { return e.constructor.name; } }
const a = new A();
let out = [a.run(), A.is(a), A.is({}), t(() => A.is(1)), t(() => a.bad1()), t(() => a.bad2()), t(() => a.bad3())];
out.push(t(() => A.prototype.run.call({})));
const s = out.join("|");
if (s !== "1,5,8,8,10,110,20,21,44,7,9,6,10,11,11|true|false|TypeError|TypeError|TypeError|TypeError|TypeError") throw new Error("got " + s);
