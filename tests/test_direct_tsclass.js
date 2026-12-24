"use types";
function main(a: i32 | null): i32 {
    interface I { m(): number }
    abstract class Base<T> implements I {
        abstract m(): number;
        x: number = 3;
        n(): number { return this.m() + this.x; }
    }
    class D extends Base<i32> implements I, Object {
        m(): number { return 4; }
    }
    const b = a!;
    return b! + new D().n();
}
if (main(4) !== 11) throw Error("tsclass " + main(4));
