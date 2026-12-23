"use types";
const EXPECT = "ax|by|innerfin|r=r|{\"value\":1,\"done\":false}|{\"value\":2,\"done\":false}|{\"value\":10,\"done\":false}|{\"value\":20,\"done\":false}|{\"value\":\"end\",\"done\":true}|{\"done\":true}|innerfin|{\"value\":\"early\",\"done\":true}|innerfin|caught boom|in:T|{\"value\":99,\"done\":false}|ar=ar|1+2+7";
const log=[];
function* inner(){ try { const a = yield 1; log.push("a"+a); const b = yield 2; log.push("b"+b); return "r"; } finally { log.push("innerfin"); } }
function* outer(){ const r = yield* inner(); log.push("r="+r); yield* [10,20]; return "end"; }
let g=outer(); log.push(JSON.stringify(g.next()), JSON.stringify(g.next("x")), JSON.stringify(g.next("y")), JSON.stringify(g.next()), JSON.stringify(g.next()), JSON.stringify(g.next()));
g=outer(); g.next(); log.push(JSON.stringify(g.return("early")));
g=outer(); g.next(); try { g.throw(new Error("boom")); } catch(e){ log.push("caught "+e.message); }
function* it2(){ try { yield 1; } catch(e){ log.push("in:"+e); yield 99; } }
function* o2(){ yield* it2(); }
g=o2(); g.next(); log.push(JSON.stringify(g.throw("T")));
async function* ai(){ yield 1; yield 2; return "ar"; }
async function* ao(){ const r = yield* ai(); log.push("ar="+r); yield* [7]; }
(async()=>{ const out=[]; for await (const v of ao()) out.push(v); log.push(out.join("+")); const got = log.join("|"); if (got !== EXPECT) throw Error("test failed: " + got); console.log("direct yield* OK"); })();
