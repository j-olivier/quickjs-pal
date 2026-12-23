"use strict";
var log = [];
function f() {
    class A {
        static a = 1;
        static { log.push("blk1:" + this.a + A.name); this.b = this.a + 1; }
        static c = this.b + 1;
        static { log.push("blk2:" + this.c); var local = 5; this.d = local; }
        x = 2;
    }
    class B { static { log.push("only"); } }
    log.push(A.b, A.c, A.d, new A().x, typeof B);
    return log;
}
var got = f().join("|");
if (got !== "blk1:1A|blk2:3|only|2|3|5|2|function") throw new Error("direct static: " + got);
