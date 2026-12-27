"use types";
enum E { A = 1, B }
enum E { C = A + 5, D = B * 10 }
if ([E.A, E.B, E.C, E.D, E[6]].join() !== "1,2,6,20,C") throw new Error("reopen");
function f() { enum F { X = 2 } enum F { Y = X + 1 } return F.Y; }
if (f() !== 3) throw new Error("local");
print("enum reopen OK");
