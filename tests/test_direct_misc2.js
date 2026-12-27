var out = [];
try { throw {a: 1, b: [2, 3]}; } catch ({a, b: [x, y]}) { out.push(a, x, y); }
try { throw [7, 8]; } catch ([p, q]) { out.push(p, q); }
var o = { ["k" + 1]: function () {}, ["c"]: class {} };
out.push(o.k1.name, o.c.name);
function f(arguments) { return arguments; }
out.push(f(9));
var n = new class { constructor() { this.v = 4; } };
out.push(n.v);
var r = new (function () { this.z = 6; });
out.push(r.z);
var s = out.join(",");
if (s !== "1,2,3,7,8,k1,c,9,4,6") throw new Error("misc2 mismatch: " + s);
