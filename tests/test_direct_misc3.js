var out = [], o = {}, a = [];
function k(n) { out.push(n); return n; }
[o.a, o[k("x")], a[1]] = [1, 2, 3];
({ p: o.q, ...o.rest } = { p: 4, z: 8 });
[o.d = 7] = [];
class C { #p; set() { [this.#p] = [3]; return this.#p; } 5() { return 5; } static 0x10() { return 16; } get 1E+9() { return "g"; } }
var { 0: z0, 1.5: z1, if: z2, ...zr } = { 0: "A", 1.5: "B", if: "C", s: "D" };
var args = []; for (var i = 0; i < 100; i++) args.push(i);
var big = eval("Math.max(" + args.join(",") + ")");
var arrow = eval("y=>y*2");
var s = [JSON.stringify(o), a[1], out.join(), new C().set(), new C()[5](), C[16](), new C()[1e9], z0, z1, z2, JSON.stringify(zr), big, arrow(4)].join("|");
var e = '{"a":1,"x":2,"q":4,"rest":{"z":8},"d":7}|3|x|3|5|16|g|A|B|C|{"s":"D"}|99|8';
if (s !== e) throw new Error("misc3 mismatch: " + s);
