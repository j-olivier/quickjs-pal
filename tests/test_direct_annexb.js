function f() { var r = [typeof g]; { r.push(typeof g); function g() { return 1; } } r.push(typeof g); if (true) function h() {} r.push(typeof h); return r.join(); }
function k() { let g = 1; { function g() {} } return typeof g; }
function m(a) { { function a() {} } return typeof a; }
function n() { switch (1) { case 1: function s() {} } return typeof s; }
{ function top() {} }
const out = [f(), k(), m(1), n(), typeof top].join("|");
if (out !== "undefined,function,function,function|number|number|function|function") throw Error("annexb: " + out);
print("annexb OK");
