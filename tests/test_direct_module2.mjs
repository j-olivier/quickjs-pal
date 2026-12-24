import Named, { v, bump } from "./test_direct_module_dep2.mjs";
const r = [];
r.push(Named.id, v);
bump();
r.push(v);
const m = await import("./test_direct_module_dep.mjs");
r.push(m.counter, m.default());
const p = await Promise.resolve(5);
r.push(p, import.meta.url.length > 0);
for (const x of [1, 2]) { r.push(await x); }
const got = JSON.stringify(r);
if (got !== '[7,1,11,1,"dflt",5,true,1,2]') throw Error("module2 mismatch: " + got);
console.log("direct module2 OK");
