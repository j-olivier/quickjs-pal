"use strict";
var log = [];
function f() {
    var o = { if: 2, async: 3, class: 4, get: 5, new: 6, delete: 7 };
    class K { static F() { return "F"; } static if() { return "if"; } class() { return "class"; } get new() { return "new"; } }
    var k = new K();
    delete o.delete;
    log.push(o.if, o.async, o.class, o.get, o.new, "delete" in o, K.F(), K.if(), k.class(), k.new);
    /re/.test("re");
    delete o.nothing;
    return log;
}
var got = f().join("|");
if (got !== "2|3|4|5|6|false|F|if|class|new") throw new Error("direct names: " + got);
