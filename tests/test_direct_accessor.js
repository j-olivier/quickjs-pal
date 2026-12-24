"use types";
const out = [];
class A { accessor x = 1; static accessor s = 10; accessor y: number; }
const a = new A(); out.push([a.x, a.y, A.s].join()); a.x = 5; a.y = 3; A.s = 11;
out.push([a.x, a.y, A.s, Object.getOwnPropertyNames(A.prototype).join()].join());
class B extends A { accessor z = this.x + 1; }
out.push(new B().z);
const r = out.join("|");
if (r !== "1,,10|5,3,11,constructor,x,y|2") throw Error("accessor: " + r);
print("accessor OK");
