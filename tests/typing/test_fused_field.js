/* get_loc/get_arg + get_field fused read: output must match the baseline */
var out = [];
function log(x) { out.push(String(x)); }

/* a getter that overwrites the local being read: the object must stay alive */
function selfClobber() {
    var o = { get x() { o = null; return "got"; }, y: 5 };
    var r = o.x;          /* get_loc o; get_field x */
    return r + " " + o;
}
log(selfClobber());

function argClobber(o) {
    Object.defineProperty(o, "x", { get: function() { o = 42; return "argget"; }, configurable: true });
    var r = o.x;          /* get_arg o; get_field x */
    return r + " " + o;
}
log(argClobber({}));

/* getter on the prototype, receiver must be the original object */
function viaProto() {
    var p = { get who() { return this.name; } };
    var c = Object.create(p); c.name = "child";
    return c.who;
}
log(viaProto());

/* primitives */
function prim(s, n, b, sy) { return [s.length, s.x, n.toFixed, typeof b.valueOf, typeof sy.description].join(","); }
log(prim("abc", 1, true, Symbol("d")));

/* null / undefined: error type and message */
function nul() { var o = null; return o.x; }
function und(a) { return a.x; }
try { nul(); } catch (e) { log(e.name + ": " + e.message); }
try { und(undefined); } catch (e) { log(e.name + ": " + e.message); }

/* line number of the exception */
function lineOf(f) { try { f(); } catch (e) { return e.stack.split("\n")[0].replace(/\s+/g, " "); } }
log(lineOf(function() {
    var o = null;
    var z = 1;
    return z +
        o.field;
}));
log(lineOf(function(a) {
    return a.
        field;
}));

/* exotic receivers and proto chains */
function g(o) { return o.x; }
var arr = [1]; arr.x = "ax";
log(g(arr)); log(g(function() {})); log(g(new Proxy({ x: 1 }, { get: function() { return "trap"; } })));
log(g(Object.create(Object.create({ x: "deep" }))));
log(g(Object.create(arr)));
log(g(new Uint8Array(1)));

/* local shadowing and closures: captured variables go through var_ref */
function cap() { var o = { x: 1 }; return function() { o = { x: o.x + 1 }; return o.x; }; }
var c = cap(); c(); log(c());

/* many locals: index beyond 255 stays unfused but must work */
var src = "function many() {";
for (var i = 0; i < 300; i++) src += "var v" + i + " = " + i + ";";
src += "var o = { x: 'far' }; return o.x + v299; }";
log(new Function(src + " return many();")());

/* hot loop correctness */
function Pt(x) { this.x = x; }
function sum(arr) { var s = 0; for (var i = 0; i < arr.length; i++) { var p = arr[i]; s += p.x; } return s; }
var pts = []; for (var i = 0; i < 1000; i++) pts.push(new Pt(i));
log(sum(pts)); log(sum(pts));

print(out.join("\n"));
