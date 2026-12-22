/* inline caches of the register VM (run with QJS_REGVM=1; also valid on the stack VM) */
function assert(actual, expected, message) {
    if (actual !== expected)
        throw Error("assertion failed: got |" + actual + "|, expected |" + expected + "|" +
                    (message ? " (" + message + ")" : ""));
}

function getx(o) { return o.x; }
function setx(o, v) { o.x = v; return o.x; }
function getm(o) { return o.m(); }

/* own property, then the same site sees another shape */
for (var i = 0; i < 40; i++) {
    assert(getx({x: i}), i);
    assert(getx({y: 1, x: i}), i, "second shape");
    assert(getx({}), undefined, "missing property");
}

/* the property is deleted and redefined between hits */
var o = {x: 1, y: 2};
for (var i = 0; i < 20; i++) getx(o);
delete o.x;
assert(getx(o), undefined, "after delete");
o.x = 5;
assert(getx(o), 5, "after re-add");

/* accessor replaces a data property */
var a = {x: 1};
for (var i = 0; i < 20; i++) getx(a);
Object.defineProperty(a, "x", { get: function () { return 42; }, configurable: true });
assert(getx(a), 42, "accessor");

/* prototype method cache and its invalidation */
function C() { this.v = 1; }
C.prototype.m = function () { return 1; };
var c = new C();
for (var i = 0; i < 40; i++) assert(getm(c), 1);
C.prototype.m = function () { return 2; };
assert(getm(c), 2, "method replaced");
c.m = function () { return 3; };
assert(getm(c), 3, "own property shadows");
delete c.m;
assert(getm(c), 2, "shadow removed");
Object.setPrototypeOf(c, { m: function () { return 4; } });
assert(getm(c), 4, "prototype changed");

/* a property added to the prototype chain level in between */
var base = { m: function () { return "base"; } };
var mid = Object.create(base);
var leaf = Object.create(mid);
for (var i = 0; i < 40; i++) assert(getm(leaf), "base");
mid.m = function () { return "mid"; };
assert(getm(leaf), "mid", "shadowing in the middle");

/* writes: writable, then frozen, then a setter */
var w = {x: 0};
for (var i = 0; i < 40; i++) assert(setx(w, i), i);
Object.freeze(w);
assert(setx(w, 99), 39, "frozen (sloppy write is ignored)");
var s = {x: 0};
for (var i = 0; i < 20; i++) setx(s, i);
var seen = 0;
Object.defineProperty(s, "x", { set: function (v) { seen = v; }, get: function () { return seen; } });
assert(setx(s, 7), 7, "setter");
assert(seen, 7, "setter ran");

/* array length and string length */
function getlen(o) { return o.length; }
for (var i = 0; i < 30; i++) {
    assert(getlen([1, 2, 3]), 3);
    assert(getlen("abcd"), 4);
    assert(getlen({length: 9}), 9);
}
var arr = [1, 2, 3];
function setlen(o, n) { o.length = n; return o.length; }
for (var i = 0; i < 30; i++) assert(setlen(arr, 2), 2);
assert(arr.length, 2);
assert(arr[2], undefined);

/* many shapes at one site */
for (var i = 0; i < 100; i++) {
    var obj = {};
    obj["p" + i] = i;
    obj.x = i;
    assert(getx(obj), i);
}

/* a cycle through a prototype that references a function using the cache */
(function () {
    for (var i = 0; i < 200; i++) {
        var proto = {};
        var f = function () { return this.q; };
        proto.f = f;
        var inst = Object.create(proto);
        inst.q = i;
        assert(inst.f(), i);
    }
})();

print("regic OK");
