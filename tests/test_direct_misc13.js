function assert(a, b) { if (a !== b) throw Error("got " + a + ", expected " + b); }
function run(src) { return (0, eval)(src); }
/* recursion and later-declared typed callees */
assert(run('"use types"; (function() { function a(n: i32): i32 { return n < 2 ? n : a(n - 1) + a(n - 2); } return a(10); })()'), 55);
assert(run('"use types"; (function() { function a(n: i32): i32 { return b(n) + 1; } function b(n: i32): i32 { return n * 2; } return a(4); })()'), 9);
/* angle-bracket assertions, index signatures, generic object methods */
assert(run('"use types"; (function() { return [<number>3, <i32>7.9, <number>1 + 2].join(); })()'), "3,7,3");
assert(run('"use types"; (function() { class C { [k: string]: any; x: number = 1; } return new C().x; })()'), 1);
assert(run('"use types"; (function() { const o = { m<T>(x: T): T { return x; } }; return o.m(5); })()'), 5);
/* compound assignment on typed array elements */
assert(run('"use types"; (function() { const x = new Float64Array([0, 1]); x[1] += 1.5; x[1] *= 2; return x[1]; })()'), 5);
print("direct misc13 OK");
