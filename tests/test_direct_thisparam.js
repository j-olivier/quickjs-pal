"use types";
function g(this: any, ...r: number[]) { return this + ":" + r.length; }
if (g.call(5, 1, 2) !== "5:2") throw new Error("this+rest");
function h(this: object, a = 3) { return a; }
if (h() !== 3) throw new Error("this+default");
class D { m?(): void; n?() { return 7; } o?<T>(x: T): T; }
if (new D().n() !== 7) throw new Error("optional method");
print("this parameter and optional methods OK");
