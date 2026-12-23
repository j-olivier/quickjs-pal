var log = [];
function R(n, fail) { return { async [Symbol.asyncDispose]() { log.push("a" + n); await null; log.push("z" + n); if (fail) throw new Error("e" + n); } }; }
async function f() { await using x = R(1); await using y = R(2); using z = { [Symbol.dispose]() { log.push("sync"); } }; log.push("body"); return 5; }
async function g() { try { await using x = R(3, true); throw new Error("b"); } catch (e) { log.push(e.name + ":" + e.message + ":" + (e.error && e.error.message) + ":" + (e.suppressed && e.suppressed.message)); } }
f().then(v => g().then(() => { var got = v + "|" + log.join(","); if (got !== "5|body,sync,a2,z2,a1,z1,a3,z3,SuppressedError::e3:b") throw new Error("assert " + got); }));
