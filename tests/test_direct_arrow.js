function plain() {
    const f = () => this.v;
    const g = x => x + this.v;
    const h = (a, b = 2, ...r) => a + b + r.length;
    const k = () => arguments.length + arguments[0];
    const n = () => new.target === undefined;
    const blk = (x) => { let s = 0; for (let i = 0; i < x; i++) s += i + this.v; return s; };
    return [f(), g(1), h(1), h(1, 5, 7, 8), k(), n(), blk(3)].join(",");
}
function sloppy(a) {
    const m = () => { arguments[0] = 9; return a; };
    return m();
}
class B { m() { return "B"; } get x() { return 4; } }
class C extends B {
    m() { const f = () => super.m() + super.x + this.y; return f(); }
    constructor() { super(); this.y = 1; }
}
const counter = (() => { let n = 0; return () => ++n; })();
counter(); counter();
const asyncArrow = async (x) => (await x) + 1;
const asyncBlock = async x => { const v = await x; return v * 2; };
const q = { v: 10, a() { return [1, 2, 3].map(x => x * this.v).join("+"); }, b: () => typeof this };
let res = [];
res.push(plain.call({ v: 5 }, 7));
res.push(sloppy(1));
res.push(new C().m());
res.push(counter());
res.push(q.a(), q.b());
res.push(((a, b) => a * b)(3, 4), (() => ({ o: 1 }))().o, (x => y => x + y)(1)(2));
res.push(((x) => { try { return x(); } catch (e) { return "caught"; } })(() => { throw 1; }));
let done = "";
Promise.all([asyncArrow(1), asyncBlock(2)]).then(v => { if (v.join("/") !== "2/4") throw new Error("async " + v); });
const s = res.join("|");
if (s !== "5,6,3,8,8,true,18|9|B41|3|10+20+30|object|12|1|3|caught") throw new Error("got " + s);
