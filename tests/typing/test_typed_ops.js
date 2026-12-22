function eq(a, b, m) { if (!Object.is(a, b)) throw Error(m + ": got " + a + " expected " + b); }
var x = 2147483647, y = -2147483648, z = 0, n = -5;
eq((x|0) + (1|0), 2147483648, "add overflow");
eq((y|0) - (1|0), -2147483649, "sub overflow");
eq((x|0) * (x|0), 4611686014132420609, "mul overflow");
eq((z|0) * (n|0), -0, "mul -0");
eq((n|0) * (z|0), -0, "mul -0 b");
eq((z|0) * (z|0), 0, "mul +0");
eq(3 * 4 + 5 - 1, 16, "literals");
eq((1.5|0) + (2.7|0), 3, "trunc");
eq(("7"|0) + (1|0), 8, "string coerced");
var threw = false;
try { (1n|0) + (1|0); } catch (e) { threw = e instanceof TypeError; }
eq(threw, true, "bigint mix");
eq(1n + 2n, 3n, "bigint untouched");
eq("a" + 1 + 2, "a12", "string concat");
eq(1 + 2 + "a", "3a", "left-assoc");
console.log("typed ops OK");

/* number (int32 or float64) typed ops */
eq(1.5 + 2, 3.5, "float+int");
eq(2 + 1.5, 3.5, "int+float");
eq(0.1 + 0.2, 0.30000000000000004, "float+float");
eq(1.5 + 1.5, 3, "float result integral");
eq(Number.isInteger(1.5 + 1.5), true, "integral float");
eq(5 - 2.5, 2.5, "sub");
eq(2.5 * 4, 10, "mul");
eq(-1.5 * 0, -0, "mul -0 float");
eq(0 * -1.5, -0, "mul -0 float b");
eq(1 / 4, 0.25, "div int/int");
eq(6 / 3, 2, "div exact");
eq(1 / 0, Infinity, "div zero");
eq(-1 / 0, -Infinity, "div -zero");
eq(0 / 0, NaN, "NaN");
eq(1.5 / 0.5, 3, "div float");
eq(1 / (0 * -1), -Infinity, "div by -0");
eq((2147483647 | 0) + 0.5, 2147483647.5, "int32 + float");
eq((x|0) * 3 + 1, 6442450942, "chain mul then add");
eq((x|0) * 3 - 1.5, 6442450939.5, "chain sub float");
eq(+"3" + 1, 4, "unary plus");
eq(+"3" * 2.5, 7.5, "unary plus mul");
eq(1.5 + +"2", 3.5, "float + unary plus");
eq(1.5 + "2", "1.52", "float + string stays concat");
eq("2" - 1.5, 0.5, "string - float");
eq(7.5 % 2, 1.5, "mod float");
eq((7.5 % 2) + 1, 2.5, "mod then add");
eq(-7 >>> 0, 4294967289, "shr");
eq((-7 >>> 0) + 1, 4294967290, "shr then add");
eq((1 << 31) + (1 << 31), 0 - 4294967296, "shl overflow");
threw = false;
try { 1.5 * 1n; } catch (e) { threw = e instanceof TypeError; }
eq(threw, true, "float*bigint");
threw = false;
try { +1n; } catch (e) { threw = e instanceof TypeError; }
eq(threw, true, "unary plus bigint");
var big = 10n;
eq(big * 2n + 1n, 21n, "bigint untouched 2");
eq(0.5 + (1 | 0) + (2 | 0), 3.5, "left-assoc mixed");
console.log("float ops OK");

/* fused constant operands: compare the immediate forms against the same
   operations on non-constant operands (which are never fused) */
function imm(v) { return [v & 255, v & 65535, v & -1, v << 3, v << 31, v >> 2, v >> 31, v >= 0, v >= 5, v >= -3, v >= 127, v >= -128, v >= 128, v >= 100000]; }
function ref(v) {
    var a = 255, b = 65535, c = -1, d = 3, e = 31, f = 2, g = 5, h = -3, i = 127, j = -128, k = 128, l = 100000, z = 0;
    return [v & a, v & b, v & c, v << d, v << e, v >> f, v >> e, v >= z, v >= g, v >= h, v >= i, v >= j, v >= k, v >= l];
}
var vals = [0, 1, -1, 5, 4, 300, -7, 127, 128, -128, -129, 65535, 65536, 2147483647, -2147483648, 4294967296, 5e9, -5e9,
            1.9, -1.5, 0.5, -0, NaN, Infinity, -Infinity, "12", "abc", "", null, undefined, true, false,
            { valueOf() { return 6; } }, [7], 1n, 2n ** 70n, -3n];
vals.forEach(function (v) {
    var a, b, ea, eb;
    try { a = imm(v).map(String).join(); } catch (e) { ea = e.constructor.name; }
    try { b = ref(v).map(String).join(); } catch (e) { eb = e.constructor.name; }
    eq(ea, eb, "error kind for " + String(typeof v === "object" ? "obj" : v));
    eq(a, b, "value for " + String(typeof v === "object" ? "obj" : v));
});
function throws(f, ctor, m) {
    var ok = false;
    try { f(); } catch (e) { ok = e instanceof ctor; }
    eq(ok, true, m);
}
throws(function () { return Symbol() & 255; }, TypeError, "symbol & imm");
throws(function () { return Symbol() >= 0; }, TypeError, "symbol >= imm");
throws(function () { return ({ valueOf() { throw new RangeError("boom"); } }) & 255; }, RangeError, "valueOf throws &");
throws(function () { return ({ valueOf() { throw new RangeError("boom"); } }) >= 0; }, RangeError, "valueOf throws >=");
var cnt = 0;
for (var j = 0; j < 1000; j++) {
    try { ({ valueOf() { throw new RangeError("x"); } }) << 1; } catch (e) { cnt++; }
}
eq(cnt, 1000, "repeated exceptions");
console.log("imm ops OK");
