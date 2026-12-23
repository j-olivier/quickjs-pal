"use types";
enum E { A, B = 5, C, D = "x", G = 7, F = 2 * 3 }
enum E { H = 100 }
function f() {
  enum L { P, Q = 7 }
  return L.P + "," + L.Q + "," + L[7] + "," + L[0];
}
var got = E.A + "," + E.B + "," + E.C + "," + E.D + "," + E.F + "," + E.G + "," + E[5] + "," + E[6] + "," + E.x + "," + E.H + "," + E[100] + "|" + f();
if (got !== "0,5,6,x,6,7,B,F,undefined,100,H|0,7,Q,P") throw new Error("assert " + got);
