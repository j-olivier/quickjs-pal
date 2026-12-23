"use types";
function add(a: i32, b: i32): i32 { return a + b; }
function half(x: f64): f64 { return x / 2; }
function outer(n: i32) {
  function sq(x: i32): i32 { return x * x; }
  function use(k: i32): i32 { return sq(k) + add(k, 1); }
  let s: i32 = 0;
  for (let i: i32 = 0; i < n; i++) s = s + use(i) + sq(add(i, 2));
  return s;
}
function g() { return half(add(3, 4)) + add(1, 2) * 2; }
var got = outer(5) + "|" + g();
if (got !== "135|9.5") throw new Error("assert " + got);
