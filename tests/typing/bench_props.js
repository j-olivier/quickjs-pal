/* property access / refcount microbenchmarks: prints "name N ms result" */
function bench(name, f) {
    var t = Date.now();
    var r = f();
    print(name + "  " + (Date.now() - t) + " ms " + r);
}

var N = 20000000;

function Point(x, y) { this.x = x; this.y = y; this.z = 0; }
Point.prototype.sum = function() { return this.x + this.y; };

bench("get_field own (local obj)", function() {
    var o = new Point(1, 2), s = 0;
    for (var i = 0; i < N; i++) s += o.x + o.y + o.z;
    return s;
});

bench("put_field own", function() {
    var o = new Point(1, 2);
    for (var i = 0; i < N; i++) { o.x = i; o.y = i; o.z = i; }
    return o.x + o.y + o.z;
});

bench("this.field in method", function() {
    var o = new Point(1, 2), s = 0;
    for (var i = 0; i < N / 2; i++) s += o.sum();
    return s;
});

bench("wide object (30 props)", function() {
    var o = {};
    for (var k = 0; k < 30; k++) o["p" + k] = k;
    o.x = 1;
    var s = 0;
    for (var i = 0; i < N; i++) s += o.x + o.p3 + o.p20;
    return s;
});

bench("polymorphic site (4 shapes)", function() {
    var a = [{x:1}, {y:0, x:2}, {y:0, z:0, x:3}, {y:0, z:0, w:0, x:4}], s = 0;
    for (var i = 0; i < N; i++) s += a[i & 3].x;
    return s;
});

bench("get_arg.field (param obj)", function() {
    function f(o) { return o.x + o.y; }
    var o = new Point(3, 4), s = 0;
    for (var i = 0; i < N; i++) s += f(o);
    return s;
});

bench("proto method call", function() {
    var o = new Point(1, 2), s = 0;
    for (var i = 0; i < N / 2; i++) s += o.sum();
    return s;
});

bench("linked list walk", function() {
    var head = null;
    for (var i = 0; i < 1000; i++) head = { v: i, next: head };
    var s = 0;
    for (var r = 0; r < 20000; r++)
        for (var n = head; n; n = n.next) s += n.v;
    return s;
});
