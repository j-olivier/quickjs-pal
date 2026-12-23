"use types";
const EXPECT = "a|b|c#a|b|c#1,2|\\x41|#A|#3|plain#plain#|mh5|mz6|true|true|true|false|a\\x411b";
const log=[];
function tag(s, ...v){ return s.raw.join("|") + "#" + s.join("|") + "#" + v.join(","); }
const o={ t(s,a){ return this===o ? "m"+s[0]+a : "bad"; } };
function same(s){ return s; }
function site(){ return same`x`; }
log.push(tag`a${1}b${2}c`, tag`\x41${3}`, tag`plain`, o.t`h${5}`, o["t"]`z${6}`);
log.push(site()===site(), Object.isFrozen(site()), Object.isFrozen(site().raw), tag`\unicode`.indexOf("undefined")>=0);
log.push(String.raw`a\x41${1}b`);
const got = log.join("|"); if (got !== EXPECT) throw Error("test failed: " + got); console.log("direct tagged templates OK");
