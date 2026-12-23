function f(o, k) { var r = []; r.push(delete o.a); r.push(delete o[k]); r.push(Object.keys(o).join()); return r.join("|"); }
var got = f({a: 1, b: 2, c: 3}, "b");
if (got !== "true|true|c") throw new Error("assert " + got);
