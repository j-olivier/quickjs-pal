var r = [];
var o = {a: {b: {b: {c: 1}}}};
r.push(delete o.a?.b.b.c, o.a.b.b.c, delete ({}).a?.b.c, delete o.zz?.());
class B {}
class C extends B {
  t(arr) {
    [super.x, super["y"] = 5, ...super.z] = arr;
    ({a: super.p, b: super["q"] = 8} = {a: 1});
    return [this.x, this.y, this.z.join("-"), this.p, this.q].join("");
  }
}
r.push(new C().t([1, undefined, 3, 4]));
var k = {0n: "a", 1n() { return 1; }};
r.push(Object.keys(k).join("|"), k[1].name);
label: function g() {}
r.push(typeof g, g.name);
try { (function () { async
  function foo() {} })(); } catch (e) { r.push(e.name); }
want = "true,,true,true,15" + "3-418" + ",0|1,1,function,g,ReferenceError";
if (r.join() !== want) throw Error(r.join());
print("ok");
