var log=[];
class D { static a = 1; static { D.b = this.a + 1; var k = 5; D.c = () => k; } static u = 5; static { this.v = D.u * 2 } }
log.push(D.a, D.b, D.c(), D.u, D.v);
class E { static { try { throw 1 } catch (e) { E.t = e } } static { E.f = function(){ return this === E } } }
log.push(E.t, E.f.call(E));
if (log.join('|') !== '1|2|5|5|10|1|true') throw Error('static block mismatch: ' + log.join('|'));
