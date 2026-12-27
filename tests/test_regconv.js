/* conversions added to the register VM: arguments objects, new.target, home
   object, array literals, compound element assignment, typeof tests
   (run with QJS_VMOPT=1; also valid on the stack VM) */
function assert(actual, expected, message) {
    if (actual !== expected)
        throw Error("assertion failed: got |" + actual + "|, expected |" + expected + "|" +
                    (message ? " (" + message + ")" : ""));
}
function warm(f) { for (var i = 0; i < 3; i++) f(); }

/* mapped arguments alias the parameters */
function mapped(a, b) {
    arguments[0] = 10;
    b = 20;
    return [a, arguments[1], arguments.length];
}
for (var i = 0; i < 5; i++) {
    var r = mapped(1, 2, 3);
    assert(r[0], 10, "param follows arguments[0]");
    assert(r[1], 20, "arguments[1] follows param");
    assert(r[2], 3, "extra argument counted");
}
assert(mapped(1)[2], 1, "fewer arguments than parameters");

/* the arguments object outlives the frame */
function keep(a) { return arguments; }
var saved = keep(7, 8, 9);
for (var i = 0; i < 5; i++) keep(i);
assert(saved[0] + saved[1] + saved[2], 24, "kept arguments");
assert(saved.length, 3);

/* arguments beyond the declared parameters, called through apply and a
   direct call with more values than parameters */
function sum() { var s = 0; for (var i = 0; i < arguments.length; i++) s += arguments[i]; return s; }
for (var i = 0; i < 5; i++) {
    assert(sum(1, 2, 3, 4, 5), 15);
    assert(sum.apply(null, [1, 2, 3]), 6);
    assert(sum(), 0);
}

/* strict mode: unmapped arguments */
function strict(a) { "use strict"; a = 5; return arguments[0]; }
for (var i = 0; i < 5; i++) assert(strict(1), 1, "unmapped");

/* a closure sees the parameter changed through arguments */
function cl(a) {
    var f = function () { return a; };
    arguments[0] = 99;
    return f();
}
for (var i = 0; i < 5; i++) assert(cl(1), 99, "closure and arguments");

/* new.target, this function, home object */
function NT() { return new.target; }
for (var i = 0; i < 5; i++) {
    assert(NT(), undefined, "plain call");
    assert(new NT() instanceof Object, true);
}
function NT2() { this.t = new.target === NT2; }
assert(new NT2().t, true);
var fact = function me(n) { return n <= 1 ? 1 : n * me(n - 1); };
for (var i = 0; i < 5; i++) assert(fact(5), 120, "named function expression");
class A { m() { return 1; } }
class B extends A { m() { return super.m() + 1; } }
for (var i = 0; i < 5; i++) assert(new B().m(), 2, "super call");
var o = { __proto__: { v: 3 }, get() { return super.v; } };
for (var i = 0; i < 5; i++) assert(o.get(), 3, "super property");

/* array literals */
function lit(a, b) { return [a, b, a + b, "x"]; }
for (var i = 0; i < 5; i++) {
    var l = lit(i, 2);
    assert(l.length, 4);
    assert(l[2], i + 2);
}
assert([].length, 0);
assert([1, , 3].length, 3);
function spread(a) { return [0, ...a, 4]; }
assert(spread([1, 2, 3]).join(), "0,1,2,3,4");

/* compound assignment on an element and element calls */
function bump(a, i) { a[i] += 5; a[i]++; return a[i]; }
function calls(o, k) { return o[k](); }
var arr = [1, 2, 3];
for (var i = 0; i < 5; i++) assert(bump([1, 2, 3], 1), 8);
var obj = { f: function () { return "f"; } };
for (var i = 0; i < 5; i++) assert(calls(obj, "f"), "f");
var s = "abc";
function cs(x, i) { x[i] += "!"; return x[i]; }
var ob2 = { p: "q" };
for (var i = 0; i < 5; i++) assert(cs(ob2, "p"), "q" + "!".repeat(i + 1));

/* typeof comparisons, including an undeclared name */
function t1(x) { return typeof x === "undefined"; }
function t2(x) { return typeof x === "function"; }
function t3() { return typeof neverDeclared === "undefined"; }
function t4() { return typeof neverDeclared; }
for (var i = 0; i < 5; i++) {
    assert(t1(undefined), true);
    assert(t1(0), false);
    assert(t2(function () {}), true);
    assert(t2(class {}), true);
    assert(t2({}), false);
    assert(t3(), true, "undeclared name");
    assert(t4(), "undefined");
}
function bad() { return neverDeclared2; }
for (var i = 0; i < 3; i++) {
    var threw = false;
    try { bad(); } catch (e) { threw = e instanceof ReferenceError; }
    assert(threw, true, "reference error still thrown");
}

/* try, catch and finally in converted code */
function tf1(x) { var l = []; try { if (x == 1) throw 'e1'; if (x == 2) return 'ret'; l.push('body'); } catch (e) { l.push('catch ' + e); } finally { l.push('fin'); } return l.join(); }
assert(tf1(0), 'body,fin'); assert(tf1(1), 'catch e1,fin'); assert(tf1(2), 'ret');
function tf2() { var r = ''; for (var i = 0; i < 5; i++) { try { try { if (i == 1) continue; if (i == 3) break; r += i; } finally { r += 'a'; } } finally { r += 'b'; } } return r; }
assert(tf2(), '0abab2abab');
function tf3() { var log = []; try { try { throw 1; } catch (e) { log.push('c' + e); throw 2; } finally { log.push('f1'); } } catch (e2) { log.push('o' + e2); } return log.join(); }
assert(tf3(), 'c1,f1,o2');
function tf4() { try { return 'a'; } finally { try { throw 1; } catch (e) {} } }
assert(tf4(), 'a');
function tf5(n) { try { return n > 0 ? tf5(n - 1) + 1 : 0; } finally { n = 0; } }
assert(tf5(20), 20);
function tf6() { var s = 0; try { try { try { try { try { s = 1; throw 0; } catch (e) { s++; } } finally { s++; } } catch (e) {} } finally { s++; } } catch (e) {} return s; }
assert(tf6(), 4);

/* small operations: rest, spread with holes, object rest, computed keys, closure TDZ */
function mo1(a, ...r) { return a + ':' + r.length; }
assert(mo1(1, 2, 3), '1:2');
function mo2(x) { var a = [1, , 3, ...x, , 9]; return a.length + ',' + (1 in a) + ',' + a[3]; }
assert(mo2([7, 8]), '7,false,7');
function mo3(o) { var { a, ...rest } = o; return a + Object.keys(rest).join(); }
assert(mo3({ a: 1, b: 2, c: 3 }), '1b,c');
function mo4(k) { var o = { [k]: 1, [k + 1]: 2, ...{ z: 3 } }; return Object.keys(o).join(); }
assert(mo4('p'), 'p,p1,z');
function mo5() { var f = () => v; var r; try { f(); } catch (e) { r = e.name; } let v = 1; return r + f(); }
assert(mo5(), 'ReferenceError1');
function mo6() { try { null.x; } catch (e) { var { a } = { a: 5 }; return a; } }
assert(mo6(), 5);
function mo7(x) { var { p } = x; return p; }
var thr = ''; try { mo7(null); } catch (e) { thr = e.name; }
assert(thr, 'TypeError');

print("regconv OK");


/* for-of / for-in */
(function () {
    function a(x) { var r = []; for (var v of x) { if (v == 3) continue; if (v == 5) break; r.push(v); } return r.join(); }
    assert(a([1,2,3,4,5,6]), '1,2,4');
    function b(x) { for (var v of x) { if (v == 2) return 'r' + v; } return 'none'; }
    assert(b([1,2,3]) + b([1]), 'r2none');
    function c(o) { var k = []; for (var p in o) k.push(p); return k.join(); }
    assert(c({a:1,b:2}), 'a,b');
    var closed = 0;
    var it = {[Symbol.iterator]() { return {next() { return {value:1,done:false}; }, return() { closed++; return {}; }}; }};
    function d(x) { try { for (var v of x) { throw 'boom'; } } catch (e) { return e; } }
    assert(d(it) + closed, 'boom1');
    function e(x) { for (var [p,q] of x) { if (p) return q; } }
    assert(e([[0,1],[1,2]]), 2);
    function g(x) { var n = 0; for (var i of x) for (var j of x) { if (j > i) break; n++; } return n; }
    assert(g([1,2,3]), 6);
})();


/* classes */
(function () {
    class A { constructor(x) { this.x = x; } get dbl() { return this.x * 2; } static s() { return 's'; } m() { return 'A' + this.x; } }
    class B extends A { constructor(x) { super(x + 1); } m() { return 'B' + super.m(); } }
    assert(new B(1).m() + new B(2).dbl + A.s() + B.s(), 'BA2' + 6 + 'ss');
    class C { #p = 3; static #q = 4; #m() { return this.#p; } get() { return this.#m() + C.#q; } set(v) { this.#p = v; return this; } has(o) { return #p in o; } }
    assert(new C().set(10).get(), 14);
    assert(new C().has(new C()) + '' + new C().has({}), 'truefalse');
    var k = 'dyn';
    class D { [k + '1']() { return 1; } static [k + '2']() { return 2; } }
    assert(new D().dyn1() + D.dyn2(), 3);
    var r = ''; try { A(); } catch (e) { r = e.name; }
    assert(r, 'TypeError');
    class E extends A { constructor() { var r; try { r = this; } catch (e) { r = 'tdz'; } super(1); this.r = r; } }
    assert(new E().r, 'tdz');
    class F extends A { constructor() { return {z: 1}; } }
    assert(new F().z, 1);
    class G { static x = 5; y = G.x + 1; }
    assert(new G().y, 6);
})();

/* derived this, private in, global lexical init */
(function () {
    class A { constructor() { this.a = 1; } }
    class B extends A { constructor() { super(); var r = ''; try { super(); } catch (e) { r = e.name; } this.r = r; } }
    assert(new B().r, 'ReferenceError');
    class C { #x; static has(o) { return #x in o; } static m() {} }
    assert(C.has(new C()) + '' + C.has({}), 'truefalse');
})();

/* using, delete of global vars, throw_error */
(function () {
    var log = [];
    function u() { using a = { [Symbol.dispose]() { log.push('d'); } }; log.push('b'); }
    u();
    assert(log.join(), 'b,d');
    globalThis.gdel = 1;
    function dl() { return delete gdel; }
    assert(dl() + '' + typeof gdel, 'trueundefined');
    function ro() { const c = 1; try { c = 2; } catch (e) { return e.name; } }
    assert(ro(), 'TypeError');
})();

/* generators and async functions in the register VM (print the result: the checks run after the jobs) */
(function () {
    function* g(a) { var x = yield a; var y = yield x + 1; return x + y; }
    var it = g(1), r = [];
    r.push(it.next().value); r.push(it.next(10).value); var last = it.next(5); r.push(last.value, last.done);
    assert(r.join(), '1,11,15,true');
    function* g2() { try { yield 1; yield 2; } finally { yield 'f'; } }
    var i2 = g2(); i2.next(); assert(i2.return(9).value, 'f'); assert(i2.next().value, 9);
    function* g3() { try { yield 1; } catch (e) { yield 'c' + e; } }
    var i3 = g3(); i3.next(); assert(i3.throw('x').value, 'cx');
    function* g4() { for (var i = 0; i < 3; i++) yield i; }
    assert([...g4()].join(), '0,1,2');
    function* g5(a, b) { yield arguments.length; yield a + b; }
    assert([...g5(1, 2, 3)].join(), '3,3');
    var log = [];
    async function af(x) { log.push('a'); var v = await x; log.push('b' + v); try { await Promise.reject('e'); } catch (e) { log.push(e); } return v * 2; }
    af(4).then(function (v) { log.push('r' + v); assert(log.join(), 'a,s,b4,e,r8'); });
    log.push('s');
    async function ae() { throw new Error('boom'); }
    ae().catch(function (e) { assert(e.message, 'boom'); });
})();

/* yield* and for await */
{
    function* inner() { try { const a = yield 1; const b = yield a + 1; return b * 2; } finally { log.push('fin'); } }
    function* outer() { const r = yield* inner(); yield r; yield* [7, 8]; return 'end'; }
    var log = [];
    var g = outer(), out = [];
    out.push(g.next().value, g.next(10).value, g.next(5).value, g.next().value, g.next().value, g.next().value);
    assert(out.join(), '1,11,10,7,8,end');
    assert(log.join(), 'fin');
    log = [];
    g = outer(); g.next();
    assert(g.return(42).value, 42);
    assert(log.join(), 'fin');
    log = [];
    g = outer(); g.next();
    var thrown = '';
    try { g.throw(new Error('boom')); } catch (e) { thrown = e.message; }
    assert(thrown, 'boom');
    assert(log.join(), 'fin');
    var r2 = 0;
    try { (function*() { yield* 5; })().next(); } catch (e) { r2 = e instanceof TypeError; }
    assert(r2, true);

    async function* ag() { try { yield 1; yield 2; yield 3; } finally { log.push('agfin'); } }
    async function* ag2() { yield 0; yield* ag(); yield 4; }
    async function fa() {
        var s = [];
        for await (var x of ag2()) s.push(x);
        for await (var y of ag()) { s.push(y); if (y == 2) break; }
        for await (var z of [Promise.resolve(9), 10]) s.push(z);
        try { for await (var w of ag()) { throw new Error('x'); } } catch (e) { s.push(e.message); }
        return s.join();
    }
    log = [];
    var res;
    fa().then(function(v) { res = v; });
    var spin = 0;
    (function drain() { if (res === undefined && spin++ < 50) Promise.resolve().then(drain); else
        assert(res, '0,1,2,3,4,1,2,9,10,x'); })();
}

/* using declarations */
{
    var ul = [];
    function uf() { { using a = { [Symbol.dispose]() { ul.push('a'); } }; using b = { [Symbol.dispose]() { ul.push('b'); } }; ul.push('body'); } return ul.join(); }
    assert(uf(), 'body,b,a');
    function uh() { try { using a = { [Symbol.dispose]() { throw new Error('x'); } }; using b = { [Symbol.dispose]() { throw new Error('y'); } }; } catch (e) { return e.constructor.name + e.error.message + e.suppressed.message; } }
    assert(uh(), 'SuppressedErrorxy');
    async function uah() { const l = []; { await using a = { async [Symbol.asyncDispose]() { l.push('ad'); } }; using b = { [Symbol.dispose]() { l.push('sd'); } }; l.push('b'); } return l.join(); }
    uah().then(function(v) { assert(v, 'b,sd,ad'); });
}

/* with, references, direct eval, apply and short bigints */
{
    function w1(o) { var x = 1; with (o) { x = x + 1; y = x * 2; } return x + ',' + o.y; }
    assert(w1({ x: 10 }) + '|' + w1({}), '1,undefined|2,undefined');
    function w2(o) { var r; with (o) { r = typeof zz; r += (delete q); r += f(3); } return r; }
    assert(w2({ q: 1, f(n) { return n * 2; } }), 'undefinedtrue6');
    function w3(o) { var loc = 1; function g() { return loc; } with (o) { loc = loc + 5; loc++; } return loc + ',' + g(); }
    assert(w3({}) + '|' + w3({ loc: 100 }), '7,7|1,1');
    function w4(o, arg) { with (o) { arg += 2; } return arg; }
    assert(w4({}, 1) + ',' + w4({ arg: 5 }, 1), '3,1');
    function w5(o) { with (o) { return [wa].concat(typeof b); } }
    var wa = 'g';
    assert(w5({ a: 1, [Symbol.unscopables]: { a: true }, b: 2 }).join(), 'g,number');
    function ev1(a) { var b = 2; return eval('a + b'); }
    assert(ev1(1), 3);
    function ev2() { var q = 5; eval('var z = q * 2'); return z; }
    assert(ev2(), 10);
    function ev3() { let l = 3; const f = () => eval('l + 1'); return f(); }
    assert(ev3(), 4);
    function ev4(a) { var ev = eval; return ev('typeof a'); }
    assert(ev4(1), 'undefined');
    function ev5(...r) { return eval(...r); }
    assert(ev5('1+1'), 2);
    function ap() { return Math.max.apply(null, [1, 5, 2]) + Reflect.apply(Math.min, null, [4, 3]); }
    assert(ap(), 8);
    function bg() { return String(5n + -7n) + typeof 3n + (2n ** 70n); }
    assert(bg(), '-2bigint1180591620717411303424');
}

/* generators and async functions */
{
    function* dg1(a) { var x = yield a; var y = yield x + 1; return y * 2; }
    var dit = dg1(1);
    assert([dit.next().value, dit.next(10).value, dit.next(5).value, dit.next().done].join(), '1,11,10,true');
    function* dg2() { try { yield 1; yield 2; } catch (e) { yield 'c' + e; } return 9; }
    dit = dg2();
    assert([dit.next().value, dit.throw('E').value, dit.next().value, dit.return(3).value].join(), '1,cE,9,3');
    function* dg3() { for (var i = 0; i < 3; i++) { if (i == 2) return 'r'; yield i; } }
    assert([...dg3()].join(), '0,1');
    var dob = { *m() { yield 1; }, async n() { return await 2; } };
    assert(dob.m().next().value, 1);
    async function da1(x) { var y = await x; var z = await new Promise(r => r(y + 1)); return z * 2; }
    da1(3).then(function(v) { assert(v, 8); });
    async function da2() { try { await Promise.reject(new Error('no')); } catch (e) { return e.message; } }
    da2().then(function(v) { assert(v, 'no'); });
    async function* dag() { yield 1; var r = await 5; yield r; return 'e'; }
    (async function() { var o = []; for await (var v of dag()) o.push(v); assert(o.join(), '1,5'); })();
}

/* assigning a refcounted value to an eval-declared variable must not over-release it */
(function test_eval_var_assign_object() {
    function dn(a, b) { eval("var v = a;"); v = b; return v; }
    var o = {};
    assert(dn(1, o) === o, true);
    assert(dn(1, "x"), "x");
})();

/* plain returns in generators, computed function names, super assignment, a finally that never returns */
(function test_generator_plain_return() {
    function* g(a) { if (a) return 7; yield 1; return; }
    var r = g(true).next();
    assert(r.value === 7 && r.done === true, true);
    var it = g(false); it.next();
    r = it.next();
    assert(r.value === undefined && r.done === true, true);
    function* h() { try { yield 1; } finally { return 5; } }
    var i2 = h(); i2.next();
    r = i2.return(9);
    assert(r.value === 5 && r.done === true, true);
})();
(function test_computed_name_and_super_put() {
    var k = "nm";
    var o = { [k]: function() {}, [Symbol.iterator]: () => 1 };
    assert(o.nm.name, "nm");
    var p = { set v(x) { this._v = x; } };
    var q = { __proto__: p, m() { super.v = 3; return this._v; } };
    assert(q.m(), 3);
})();
(function test_finally_never_returns() {
    function a() { try { throw 1; } finally { throw 2; } }
    var e;
    try { a(); } catch (x) { e = x; }
    assert(e, 2);
    function b() { try { return 1; } finally { return 4; } }
    assert(b(), 4);
})();

/* nip_catch below extra temporaries, and leaving a finally block with break */
(function test_nip_catch_and_finally_break() {
    var log = [];
    function s4() { l1: try { try { return 1; } finally { log.push("a"); break l1; } } finally { log.push("b"); } return 2; }
    assert(s4(), 2);
    assert(log.join(), "a,b");
    function* g1() { var obj = {}; try { obj.foo = yield; } finally { return 1; } }
    var it = g1(); it.next();
    var r = it.return(4);
    assert(r.value === 1 && r.done === true, true);
})();
