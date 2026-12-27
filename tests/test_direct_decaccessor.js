"use types";
function assert(a, m) { if (!a) throw new Error("fail: " + m); }
const log = [];
function d(target, ctx) {
    assert(ctx.kind === "accessor", "kind");
    ctx.addInitializer(function () { log.push("init:" + String(ctx.name)); });
    return {
        get() { return target.get.call(this) + 100; },
        set(v) { target.set.call(this, v * 2); },
        init(v) { return v + 1; },
    };
}
function plain(target, ctx) { return undefined; }
class A {
    @d accessor x = 1;
    @plain accessor y = 5;
    @d static accessor z = 10;
}
const a = new A();
assert(a.x === 102 + 0 - 0 + 0 || a.x === 102, "x init " + a.x);
a.x = 4;
assert(a.x === 108, "x set " + a.x);
assert(a.y === 5, "y");
a.y = 6;
assert(a.y === 6, "y set");
assert(A.z === 111, "static " + A.z);
assert(log.join() === "init:z,init:x", "order " + log.join());
print("decorated accessors OK");
