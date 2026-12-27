"use types";
var log = [];
function rec(v, ctx) { log.push(ctx.kind + ":" + String(ctx.name) + (ctx.static ? ":s" : "")); }
function wrapf(v, ctx) { rec(v, ctx); return function () { return "w" + v.call(this); }; }
function initf(v, ctx) { rec(v, ctx); return function (x) { return x + 10; }; }
var k = "dyn";
class C {
  @rec ["c" + "m"]() { return 1; }
  @wrapf [k]() { return "a"; }
  @rec static ["s" + 1]() {}
  @initf #p = 1;
  @initf ["f" + 1] = 2;
  @wrapf #m() { return "pm"; }
  @rec get #g() { return 5; }
  pm() { return this.#m(); }
  pg() { return this.#g; }
  pp() { return this.#p; }
}
const c = new C();
if (c.dyn() !== "wa") throw new Error("computed wrap " + c.dyn());
if (c.pm() !== "wpm") throw new Error("private wrap " + c.pm());
if (c.pg() !== 5) throw new Error("private getter");
if (c.pp() !== 11) throw new Error("private field " + c.pp());
if (c.f1 !== 12) throw new Error("computed field " + c.f1);
var want = "method:cm,method:dyn,method:s1:s,field:undefined,field:f1,method:undefined,getter:undefined";
if (log.join() !== want) throw new Error("log " + log.join());
console.log("decorated members OK");
