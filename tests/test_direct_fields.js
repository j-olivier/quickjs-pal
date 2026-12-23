"use strict";
var log = [];
var counter = 0;
function f() {
    class A {
        x = 1;
        y = this.x + 1;
        z;
        "q r" = 5;
        static s = 10;
        static t = A.s + 1;
        [("k" + 1)] = counter++;
        static [("sk" + 2)] = "sv";
        arrow = () => this.x;
        constructor() { log.push("ctor" + this.x); }
        m() { return this.y; }
    }
    class B extends A {
        w = this.y * 2;
        constructor() { super(); log.push("B" + this.w); }
    }
    class C { a = 1; static b = 2; }
    var a = new A(), b = new B();
    log.push(a.x, a.y, a.z, a["q r"], A.s, A.t, a.k1, A.sk2, a.arrow(), a.m(), b.w, b.k1, Object.keys(a).join(","));
    log.push(Object.keys(A).join(","), counter);
    return log;
}
class H { f1 = 3; static f2 = 4; }
log.push(new H().f1, H.f2);
var got = f().join("|");
if (got !== "3|4|ctor1|ctor1|B4|1|2||5|10|11|0|sv|1|2|4|1|x,y,z,q r,k1,arrow|s,t,sk2|2") throw new Error("direct fields: " + got);
