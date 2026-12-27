var r = [], x, async, let_ = {};
for ((x) in { attr: null }) r.push(x);
for ((x) of [23]) r.push(x);
for ((async) of [7]) r.push(async);
var l = [1], obj = {a: 1};
for ([l][0][0] in obj) r.push(l[0]);
class B {}
class C extends B { m() { for (super.p in {p1: 1, p2: 2}) r.push(this.p); for (super["q"] of [1, 2]) r.push(this.q); } }
new C().m();
function thr() { return {}; }
try { for ((thr().x) of [1]) r.push("y"); } catch (e) { r.push("e"); }
if (r.join() !== "attr,23,7,a,p1,p2,1,2,y") throw Error(r.join()); print("ok");
