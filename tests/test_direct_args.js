function f(a, b) { arguments[0] = 9; b = 5; return a + "," + arguments[1] + "," + arguments.length; }
function g(a) { var s = 0; for (var i = 0; i < arguments.length; i++) s += arguments[i]; return s + a; }
function h(a) { return function () { a++; return arguments.length + a; }; }
var got = f(1, 2) + "|" + g(1, 2, 3) + "|" + h(1)(7, 8);
if (got !== "9,5,2|7|4") throw new Error("assert " + got);
