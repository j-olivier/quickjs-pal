"use strict";
const src = `"use types";
(function () {
  const log = [];
  function seal(c, ctx) { log.push("class:" + ctx.kind + ":" + ctx.name); ctx.addInitializer(function () { log.push("init:" + this.name); }); return c; }
  function wrap(c, ctx) { return class extends c { extra() { return 7; } }; }
  function tr(f, ctx) { log.push(ctx.kind + ":" + ctx.name + ":" + ctx.static); return function (...a) { log.push("call " + ctx.name); return f.apply(this, a); }; }
  function none(v, ctx) { log.push("none:" + ctx.kind); }
  function inc(v, ctx) { return (x) => x + 1; }
  function dbl(v, ctx) { return (x) => x * 2; }
  @seal @wrap class A {
    @tr m() { return 1; }
    @tr static s() { return 2; }
    @none @tr get g() { return 3; }
    @tr set g(v) { log.push("set" + v); }
    @inc @dbl f = 5;
    @inc static sf = 1;
    @inc g2 = 10;
    plain = 4;
  }
  const a = new A();
  a.g = 8;
  return JSON.stringify([log, a.m(), A.s(), a.g, a.f, A.sf, a.g2, a.plain, a.extra()]);
})()`;
const expected = (0, eval)(src);
if (typeof expected !== "string" || expected.length < 20) throw Error("bad: " + expected);
if (expected !== '[["method:m:false","method:s:true","getter:g:false","none:getter","setter:g:false","class:class:A","init:","call g","set8","call m","call s","call g"],1,2,3,11,2,11,4,7]') throw Error('decorator mismatch: ' + expected);
console.log('direct decorators OK');
