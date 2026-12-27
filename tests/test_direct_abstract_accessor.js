"use types";
abstract class A { abstract get x(): number; abstract set x(v: number); get y() { return 1 } }
class B extends A { get x() { return 5 } set x(v) {} }
declare class D { get z(): number; set z(v: number); }
if (new B().x !== 5 || new B().y !== 1) throw new Error("abstract accessor"); console.log("abstract accessor OK");
