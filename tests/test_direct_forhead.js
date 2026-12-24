const o = {}, a = [], out = [];
for (o.p of [1, 2, 3]) out.push(o.p);
for (a[a.length] of "xyz") out.push(a.length);
for (o.k in {u: 1, v: 2}) out.push(o.k);
class C { m() { for (this.q of [7, 8]) out.push(this.q); } }
new C().m();
for (o["z"] of [5]) out.push(o.z);
for (var i = 0, j = o.p; i < 1; i++) out.push(j);
if (out.join() !== "1,2,3,1,2,3,u,v,7,8,5,3") throw Error("forhead: " + out.join());
print("forhead OK");
