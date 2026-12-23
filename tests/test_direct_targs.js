"use types";
function id<T>(x: T): T { return x; }
class B<T> { v: T; constructor(v: T) { this.v = v; } val(): T { return this.v; } }
function f(a: i32): i32 {
    const q = id<i32>(a) + id<Array<Array<i32>>>([[1]])[0][0];
    const b = new B<i32>(q);
    return b.val() + a;
}
if (f(4) !== 9) throw Error("targs " + f(4));
if (f(1) !== 3) throw Error("targs " + f(1));
