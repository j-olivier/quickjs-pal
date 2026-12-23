function f() {
  var r = [];
  function g() { return x; }
  try { g(); } catch (e) { r.push(e.name); }
  let x = 5;
  r.push(g());
  function h() { x = 7; }
  h(); r.push(x);
  const k = 1;
  try { k = 2; } catch (e) { r.push(e.name); }
  var nf = function nm() { nm = 3; return typeof nm; };
  r.push(nf());
  function s() { y = 1; }
  try { s(); } catch (e) { r.push(e.name); }
  let y;
  return r.join(",");
}
var got = f();
if (got !== "ReferenceError,5,7,TypeError,function,ReferenceError") throw new Error("assert " + got);
