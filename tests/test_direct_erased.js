"use types";
function f(a: i32): i32 {
    type N = i32;
    interface P<T> extends Object { x: T; y?: number }
    declare const zz: number;
    let n: N = a + 1;
    return n;
}
if (f(4) !== 5) throw Error("erased " + f(4));
