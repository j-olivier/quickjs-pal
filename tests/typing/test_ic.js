/* stress test for the get_field / put_field property prediction:
   the same instruction sees different shapes, deleted / redefined properties,
   prototype shadowing, ... The output must be identical on any build. */
var out = [];
function log(x) { out.push(String(x)); }

/* one site, many shapes with the property at different positions */
function getX(o) { return o.x; }
function setX(o, v) { o.x = v; return o.x; }
var objs = [];
for (var i = 0; i < 20; i++) {
    var o = {};
    for (var j = 0; j < i; j++) o["p" + j] = j;
    o.x = "x" + i;
    objs.push(o);
}
for (var round = 0; round < 3; round++)
    for (var i = 0; i < objs.length; i++) log(getX(objs[i]));
for (var i = 0; i < objs.length; i++) log(setX(objs[i], i * 2));

/* deleted property: prediction must not resurrect it */
var d = { a: 1, x: 2, b: 3 };
log(getX(d)); log(getX(d));
delete d.x;
log(getX(d));
d.x = 9;                       /* re-added at a different index */
log(getX(d));
log(setX(d, 10));

/* shadowing through the prototype chain */
var proto = { x: "proto" };
var child = Object.create(proto);
log(getX(child));
child.x = "own";
log(getX(child));
delete child.x;
log(getX(child));
log(setX(child, "again"));
log(proto.x);

/* getter / setter, redefinition at the same slot */
var g = { x: 1 };
log(getX(g));
Object.defineProperty(g, "x", { get: function() { return "getter"; }, configurable: true });
log(getX(g));
var sets = 0;
Object.defineProperty(g, "x", { set: function(v) { sets++; }, get: function() { return "g2"; }, configurable: true });
log(setX(g, 5)); log(sets);

/* non writable property */
var ro = { x: 1 };
log(setX(ro, 2));
Object.defineProperty(ro, "x", { writable: false });
log(setX(ro, 3));
log((function() { "use strict"; try { ro.x = 4; return "no throw"; } catch (e) { return e.constructor.name; } })());

/* frozen / sealed / extensible */
var fz = Object.freeze({ x: 1 });
log(setX(fz, 2));

/* exotic objects, arrays, functions, strings */
var arr = [1, 2, 3]; arr.x = "arrx";
log(getX(arr)); log(setX(arr, "arry"));
function F() {} F.x = "fx";
log(getX(F));
log(getX(new String("abc")));
log(getX("abc"));
log(getX(new Proxy({ x: "px" }, {})));
log(getX(new Proxy({ x: "px" }, { get: function(t, k) { return "trap-" + String(k); } })));
log(getX(new Uint8Array(2)));

/* many distinct properties so that indexes exceed one byte */
var big = {};
for (var i = 0; i < 400; i++) big["k" + i] = i;
big.x = "bigx";
log(getX(big)); log(getX(big)); log(setX(big, "bigy"));
for (var i = 0; i < 400; i += 2) delete big["k" + i];
log(getX(big));

/* null / undefined receivers still throw */
try { getX(null); } catch (e) { log(e.constructor.name); }
try { setX(undefined, 1); } catch (e) { log(e.constructor.name); }

/* methods through get_field2 */
function Cls() { this.v = 1; }
Cls.prototype.m = function() { return this.v; };
var inst = new Cls();
function callM(o) { return o.m(); }
log(callM(inst)); log(callM(inst));
inst.m = function() { return "own-m"; };
log(callM(inst));
delete inst.m;
log(callM(inst));

/* pc hash collisions: many functions with the same site pattern */
var fs = [];
for (var i = 0; i < 200; i++)
    fs.push(new Function("o", "return o.a + o.b + o.c" + (i % 3)));
var o2 = { c0: 1, a: 2, c1: 3, b: 4, c2: 5 };
var sum = 0;
for (var r = 0; r < 5; r++) for (var i = 0; i < fs.length; i++) sum += fs[i](o2);
log(sum);

print(out.join("\n"));
