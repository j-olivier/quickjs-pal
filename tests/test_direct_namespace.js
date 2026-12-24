"use types";
namespace N {
  export let x = 1;
  export let y = 10;
  export let z: any = null;
  let hidden = 5;
  export function inc() { x = x + 1; return x; }
  export function bump() { y += 5; y++; --y; return y; }
  export function orset() { z ||= 7; z &&= z + 1; return z; }
  export function hid() { hidden = hidden + 1; return hidden; }
  export function get() { return x + "," + y; }
  export function nested() { const f = () => { x = 100; }; f(); return N.x; }
}
const r = [N.inc(), N.x, N.bump(), N.y, N.orset(), N.z, N.hid(), N.get(), N.nested(), N.x];
const got = JSON.stringify(r);
if (got !== '[2,2,15,15,8,8,6,"2,15",100,100]') throw Error("namespace mismatch: " + got);
namespace A {
  export enum E { X, Y = 5 }
  export class K { v = 3; get() { return this.v; } }
  export const { p, q: [r] } = { p: 1, q: [2] };
  export namespace Inner { export let z = 9; export function f() { return z; } }
  export var a = 1, b = 2;
  export function fn() { return E.Y + new K().get() + p + r + Inner.f(); }
  let local = 4;
  export const sum = local + a + b;
}
namespace A {
  export let again = A.sum * 2;
}
const o = [A.E.Y, A.E[0], new A.K().get(), A.p, A.r, A.Inner.z, A.a, A.b, A.fn(), A.sum, A.again, typeof A.local];
const got3 = JSON.stringify([A.E.Y, A.E[0], new A.K().get(), A.p, A.r, A.Inner.z, A.a, A.b, A.fn(), A.sum, A.again, typeof A.local]);
if (got3 !== '[5,"X",3,1,2,9,1,2,20,7,14,"undefined"]') throw Error("namespace2 mismatch: " + got3);
