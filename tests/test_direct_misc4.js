(function () {
  var o = { a: 1, b: 2 }, g = 5, r = [];
  with (o) { r.push(delete a, delete zz, delete g, "a" in o); }
  class B { x() { return "bx"; } }
  class A extends B { n() { return () => super.x(); } }
  var big = eval("[" + Array.from({ length: 300 }, function (_, i) { return i; }).join() + "]");
  var o2 = {}; [...o2.rest] = [1, 2];
  var s = [r.join(), new A().n()(), big.length, big[299], JSON.stringify(o2)].join("|");
  if (s !== "true,true,false,false|bx|300|299|{\"rest\":[1,2]}") throw new Error("misc4 mismatch: " + s);
})();
