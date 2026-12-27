"use types";
enum E { A = 1, B = A << 1, C = (() => B + 1)(), D = 4, "x-y" = C * 2 }
if (E.B !== 2 || E.C !== 3 || E.D !== 4 || E["x-y"] !== 6 || E[2] !== "B") throw new Error("enum members");
enum F { F = 5, G = F + 1 }
if (F.G !== 6) throw new Error("shadow");
function f() { enum L { P = 3, Q = P * P } return L.Q; }
if (f() !== 9) throw new Error("local enum");
console.log("enum members OK");
