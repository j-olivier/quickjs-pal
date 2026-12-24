var out = [];
var gv = 1; globalThis.gp = 2;
function f1() { var l = 1; return delete l; }
function f2() { return delete gp; }
function f3() { return delete nothere; }
function f4() { return delete gv; }
function f5(a) { return delete a; }
function f6() { var c = 3; return (() => delete c)(); }
function f7() { return [delete gp, typeof gp].join(); }
for (var f of [f1,f2,f3,f4,f5,f6,f7]) out.push(String(f(1)));
if (out.join("|") !== "false|true|true|false|false|false|true,undefined") throw Error("delete name: " + out.join("|"));
