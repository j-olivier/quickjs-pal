function f1(o) { var x = 1, y = 2; with (o) { x = x + 1; y = x * 2; } return x + "," + y; }
function f2(o) { var r = []; with (o) { r.push(typeof zz); r.push(typeof a); } return r.join(); }
function f3(o) { var loc = 1; with (o) { loc = loc + 5; loc++; } return loc; }
function f4(o, arg) { with (o) { arg += 2; } return arg; }
function f5(o) { with (o) { return m() + this_n(); } }
function f6(o) { var g = function () { return k; }; with (o) { return (function () { return k + g(); })(); } }
var k = 100;
function this_n() { return "g"; }
var o1 = { x: 10, a: 1, loc: 7, arg: 3, k: 5, m() { return this === o1 ? "m" : "?"; } };
var s = [f1({}), f1(o1), f1({ y: 5 }), f2({ zz: 1 }), f2({}), f3({}), f3({ loc: 1 }), f4({}, 1), f4({ arg: 8 }, 1), f5(o1), f6({ k: 1 }), f6({})];
if (s.join("|") !== "2,4|1,22|2,2|number,undefined|undefined,undefined|7|1|3|1|mg|101|200")
    throw Error("with " + s.join("|"));
