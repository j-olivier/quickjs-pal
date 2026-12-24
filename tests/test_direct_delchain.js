const o = {a: {b: 1, c: 2}, k: 3}, n = null, out = [];
out.push(delete o?.a.b, o.a.b, delete n?.x, delete n?.[1], delete o.a?.c, o.a.c, delete o?.["k"], o.k);
out.push(delete o.zz?.q, delete o?.a?.b);
function f(x) { return delete x?.p.q; }
out.push(f(undefined), f({p: {q: 1}}));
if (out.join() !== "true,,true,true,true,,true,,true,true,true,true") throw Error("delchain: " + out.join());
print("delchain OK");
