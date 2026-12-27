const out = [];
var log = [], o = { x: 1, y: 2 };
with (o) { x = 5; x += 3; x++; ++x; y ||= 9; y &&= 7; x ??= 4; var z = 10; }
out.push(o.x, o.y, typeof z);
with ({ a: 1 }) { var a = 7; }
out.push(a);
var p = { get q() { log.push("get"); return 1; }, set q(v) { log.push("set" + v); } };
with (p) { q = 3; q += 2; q++; }
out.push(log.join());
function f() { var u = 1; with ({}) { u = 2; u += 3; u++; var u = u + 1; } return u; }
out.push(f());
var obj = { w: 1 };
with (obj) { w = (delete obj.w, 5); }
out.push(obj.w, typeof w);
with ({}) { newglobal = 4; }
out.push(newglobal);
function g() { var l; with ({ k: 1 }) { l = k; l++; } return l; }
out.push(g());
var po = { a: 1, b: 2 }, px, py;
with (po) { ({ a: px, b: py } = { a: 10, b: 20 }); [a, b] = [7, 8]; }
out.push(po.a, po.b, px, py);
with (po) { var { a: q2 } = { a: 3 }; }
out.push(q2);
const s = out.join("|");
if (s !== "10|7|number||set3,get,set3,get,set2|7|5|undefined|4|2|7|8|10|20|3") throw Error("withref: " + s);
print("withref OK");
