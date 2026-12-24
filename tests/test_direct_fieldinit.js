var log=[];
function P(){ log.push(Array.prototype.join.call(arguments,' ')); }
var kk = 'dyn';
class A {
  a = 1; b = this.a + 1; #p = 5; [kk] = 'c'; f = function(){}; g = () => this.#p; h;
  static s = 10; static t = A.s + 1; static #sp = 3; static q = () => A.#sp;
  #m() { return 7 } m2 = this.#m();
  static [kk + '2'] = class {};
}
var o = new A();
P(o.a, o.b, o.dyn, o.f.name, o.g(), 'h' in o, o.h, A.s, A.t, A.q(), o.m2, A.dyn2.name);
class B extends A { z = super.constructor === A; w = new.target; }
var b = new B();
P(b.z, b.w, b.a);
class C { x = 1; constructor(){ this.y = this.x + 1 } }
P(new C().y);
class D { static { this.v = 4 } static u = 5 }
P(D.v, D.u);
if (log.join('|') !== '1 2 c f 5 true  10 11 3 7 dyn2|true  1|2|4 5') throw Error('fields mismatch: ' + log.join('|'));
