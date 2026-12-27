class B { }
B.prototype.v = 5; B.prototype.n = null;
class C extends B {
  t() {
    var r = [];
    r.push(super["v"]++, super["v"], ++super["v"], super["v"]--, --super["v"]);
    r.push(super["n"] ??= 9, super["v"] &&= 7, super["v"] ||= 1);
    return r.join();
  }
}
var got = new C().t();
if (got !== "5,5,6,5,4,9,7,5") throw Error("super index: " + got);
print("ok");
