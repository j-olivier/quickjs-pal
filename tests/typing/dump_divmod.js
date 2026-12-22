/* prints div/mod results for a grid of operands; used to diff builds */
var vals = [0, -0, 1, -1, 2, 3, -3, 7, 0.5, -0.5, 1.5, -2.5, 1e-310, 5e-324, 1e308, -1e308,
            2147483647, -2147483648, 2147483648, 4294967296, 1e21, NaN, Infinity, -Infinity,
            "3", "-0", "abc", "", null, undefined, true, false, { valueOf() { return 2.5; } }, [4], 5n, -3n];
function show(v) {
    if (typeof v === "bigint") return v + "n";
    if (Object.is(v, -0)) return "-0";
    return String(v) + ":" + (Number.isInteger(v) ? "i" : typeof v);
}
function run(f, a, b) {
    try { return show(f(a, b)); } catch (e) { return e.constructor.name; }
}
var out = [];
var div = function (a, b) { return a / b; };
var mod = function (a, b) { return a % b; };
for (var i = 0; i < vals.length; i++)
    for (var j = 0; j < vals.length; j++) {
        out.push(i + "," + j + " " + run(div, vals[i], vals[j]) + " " + run(mod, vals[i], vals[j]));
    }
console.log(out.join("\n"));
