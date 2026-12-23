"use types";
const EXPECT = "srcfin|v0|v1|srcfin|srcfin|1:0|srcfin|2:0|srcfin|srcfin|srcfin|3|tf|srcfin|outer|[6,\"b\",\"ret1\",null,\"body\",\"1,2,3\",1,\"fin\"]";
const log=[];
async function* src(n){ try { for (let i=0;i<n;i++) yield i; } finally { log.push("srcfin"); } }
async function f1(){ let s=0; for await (const v of src(4)) s+=v; return s; }
async function f2(){ for await (const v of src(10)) { if (v==2) break; log.push("v"+v); } return "b"; }
async function f3(){ for await (const v of src(10)) { if (v==1) return "ret"+v; } }
async function f4(){ outer: for (const a of [1,2]) { for await (const v of src(5)) { if (v==1) continue outer; log.push(a+":"+v);} } }
async function f5(){ try { for await (const v of src(3)) { throw new Error("body"); } } catch(e){ return e.message; } }
async function f6(){ const r=[]; for await (const v of [Promise.resolve(1), 2, Promise.resolve(3)]) r.push(v); return r.join(); }
async function f7(){ let x; for await (x of src(2)) {} for await (const [a,b] of (async function*(){ yield [1,2]; })()) log.push(a+b); return x; }
async function f8(){ try { for await (const v of src(3)) { try { return "fin"; } finally { log.push("tf"); } } } finally { log.push("outer"); } }
(async()=>{ const r=[await f1(),await f2(),await f3(),await f4(),await f5(),await f6(),await f7(),await f8()];
 log.push(JSON.stringify(r)); const got = log.join("|"); if (got !== EXPECT) throw Error("test failed: " + got); console.log("direct for await OK"); })();
