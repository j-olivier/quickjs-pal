"use types";
var o = [];
class A { constructor(public x: number, private y = 2, readonly z?: string) { o.push("body"); } }
class B extends A { w = 5; constructor(public q: number) { super(q, 7); o.push("after"); } }
class C extends A { constructor(public q: number) { var f = () => super(q + 1); f(); } }
var a = new A(1), b = new B(3), c = new C(4);
o.push(a.x, a.y, a.z, b.x, b.y, b.q, b.w, c.x, c.q);
if (o.join() !== "body,body,after,body,1,2,,3,7,3,5,5,4") throw Error("param props: " + o.join());
