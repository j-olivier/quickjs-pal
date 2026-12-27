"use types";
var log = [];
function d(v, ctx) { ctx.addInitializer(function () { log.push(ctx.kind + ":" + String(ctx.name) + ":" + (this === undefined ? "u" : typeof this)); this.tag = (this.tag || "") + ctx.name; }); }
class C {
  @d m() {}
  @d get g() { return 1; }
  @d f = 1;
  @d static s() {}
  @d static sf = 2;
  other = 3;
}
if (log.join() !== "method:s:function,field:sf:function") throw new Error("static: " + log.join());
const c = new C();
if (c.tag !== "mgf") throw new Error("tag " + c.tag);
if (log.join() !== "method:s:function,field:sf:function,method:m:object,getter:g:object,field:f:object") throw new Error("log " + log.join());
if (C.tag !== "ssf") throw new Error("static tag " + C.tag);
console.log("decorator initializers OK");
