var r = [], e = 0;
function g() { r.push("g"); return {}; }
try { g() = (r.push("rhs"), 1); } catch (x) { r.push(x.constructor.name); }
try { g() += 1; } catch (x) { r.push(x.constructor.name); }
try { g()++; } catch (x) { r.push(x.constructor.name); }
try { --g(); } catch (x) { r.push(x.constructor.name); }
try { for (g() in {a: 1}) r.push("body"); } catch (x) { r.push(x.constructor.name); }
try { for (g() of [1]) r.push("body"); } catch (x) { r.push(x.constructor.name); }
for (var a = ++e in {x: 1}) r.push(a);
for (var c = (1, -1) in {z: 1}) r.push(c);
for (async of => {}; false;) ;
var async;
for (async in {q: 1}) r.push(async);
var want = "g,ReferenceError,g,ReferenceError,g,ReferenceError,g,ReferenceError,g,ReferenceError,g,ReferenceError,x,z,q";
if (r.join() !== want) throw Error(r.join());
print("ok");
