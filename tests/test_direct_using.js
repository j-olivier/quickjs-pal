var log = [];
function R(n, fail) { return { [Symbol.dispose]() { log.push("d" + n); if (fail) throw new Error("e" + n); } }; }
function a() { using x = R(1); using y = R(2); log.push("body"); return "ret"; }
function b() { try { using x = R(3); using y = R(4, true); log.push("b"); throw new Error("body"); } catch (e) { log.push(e.name + ":" + e.message + (e.suppressed ? "/" + e.suppressed.message : "") + (e.error ? "/" + e.error.message : "")); } }
function c() { for (var i = 0; i < 3; i++) { using x = R(10 + i); if (i == 1) continue; if (i == 2) break; log.push("c" + i); } }
function d() { { using x = R(20); using n = null; log.push("d"); } log.push("after"); }
function e() { try { using x = 42; } catch (err) { log.push(err.name); } }
var r = a(); b(); c(); d(); e();
var got = r + "|" + log.join(",");
if (got !== "ret|body,d2,d1,b,d4,d3,SuppressedError:/body/e4,c0,d10,d11,d12,d,d20,after,TypeError") throw new Error("assert " + got);
