"use types";
namespace A.B { export const y = 5; }
namespace A { export const z = 7; }
namespace P.Q.R { export const x = 1; export function f() { return x + 1; } }
const r = [A.B.y, A.z, A.B && A.B.y, P.Q.R.x, P.Q.R.f()].join();
if (r !== "5,7,5,1,2") throw Error("dotted: " + r);
print("dotted OK");
