"use types";
function f(x: any, y: number) {
  let a = (x as i32) + 1;
  let b = (y as f64) * 2;
  let c = (x satisfies any) as any;
  let d = 3.7 as i32;
  return a + "," + b + "," + c + "," + d;
}
var got = f("12", 2.5) + "|" + f(7.9, 1);
if (got !== "13,5,12,3|8,2,7.9,3") throw new Error("assert " + got);
