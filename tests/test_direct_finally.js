"use types";
const EXPECT = "f1,b0,fin0,fin1,b2,fin2,fin3,1,2,done,00,F00,F01,10,F10,F11,F20,in,out,f6,f7,f8,a,c1,1,,g1,{\"value\":5,\"done\":true},a1,7";
const log=[];
function f1(){ try { return 1; } finally { log.push("f1"); } }
function f2(){ try { return 1; } finally { return 2; } }
function f3(){ for (let i=0;i<5;i++){ try { if(i==1) continue; if(i==3) break; log.push("b"+i);} finally { log.push("fin"+i);} } return "done"; }
function f4(){ try { try { return "a"; } finally { log.push("in"); } } finally { log.push("out"); } }
function f5(){ outer: for (let i=0;i<3;i++){ for (let j=0;j<3;j++){ try { if (j==1) continue outer; if(i==2) break outer; log.push(i+""+j);} finally { log.push("F"+i+j);} } } }
function f6(){ try { throw 1; } catch(e){ return "c"+e; } finally { log.push("f6"); } }
function f7(){ for (const x of [1,2,3]) { try { return x; } finally { log.push("f7"); } } }
function f8(){ try { return; } finally { log.push("f8"); } }
function* g1(){ try { yield 1; return 5; } finally { log.push("g1"); } }
async function a1(){ try { return 7; } finally { log.push("a1"); } }
log.push(f1(),f2(),f3()); f5(); log.push(f4(),f6(),f7(),f8());
const it=g1(); it.next(); log.push(JSON.stringify(it.next()));
a1().then(v=>{log.push(v); const got = log.join(","); if (got !== EXPECT) throw Error("finally test failed: " + got); console.log("direct finally OK");});
