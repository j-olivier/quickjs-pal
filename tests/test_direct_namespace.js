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
