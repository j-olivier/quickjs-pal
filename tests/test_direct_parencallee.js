const o = { v: 5, m() { return this === o ? this.v : "nothis"; }, s: "k" }, out = [];
out.push((o.m)(), (o["m"])(), (0, o.m)(), (o, o.m)());
function f() { return (o.m)(); }
out.push(f(), ((o.m))());
out.push((o.s.toUpperCase)());
if (out.join() !== "5,5,nothis,nothis,5,5,K") throw Error("parencallee: " + out.join());
print("parencallee OK");
