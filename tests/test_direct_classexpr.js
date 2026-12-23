"use strict";
var log = [];
function f() {
    var A = class { x = 1; static n = this.name; m() { return 2; } };
    var B = class Named { static s = Named.name; get() { return typeof Named; } };
    var o = { k: class { static z = 3; }, ["c"]: 1 };
    var C = (class extends A { y = 5; });
    log.push(A.name, A.n, new A().x, new A().m(), B.name, B.s, new B().get(), o.k.name, o.k.z, new C().y, new C().x, (class {}).name === "", typeof class Q {});
    let Q2; Q2 = class { static s = 9; };
    log.push(Q2.name, Q2.s, new (class { constructor() { this.v = 7; } })().v);
    return log;
}
var got = f().join("|");
if (got !== "A|A|1|2|Named|Named|function|k|3|5|1|true|function|Q2|9|7") throw new Error("direct class expression: " + got);
