var o = { *g(){ yield 1; yield 2; }, async a(){ return 5; }, async *ag(){ yield 3; }, async [Symbol.asyncDispose](){}, *[Symbol.iterator](){ yield 9; }, get x(){return 1}, async: 4, get: 5 };
var got = JSON.stringify([[...o.g()], [...o], o.x, o.async, o.get, o.a() instanceof Promise, typeof o.ag().next, o.ag()[Symbol.asyncIterator] !== undefined]);
if (got !== '[[1,2],[9],1,4,5,true,"function",true]') throw Error("objmethods mismatch: " + got);
class A { constructor(...a){ this.a=a; } }
class B extends A { constructor(...x){ super(...x, 9); this.n = new.target === B; } }
class C extends A { constructor(x){ super(1, ...x); } }
class D extends A { constructor(x){ const f=()=>super(...x); f(); } }
var got2 = JSON.stringify([new B(1,2), new C([5,6]), new D([7])]);
if (got2 !== '[{"a":[1,2,9],"n":true},{"a":[1,5,6]},{"a":[7]}]') throw Error("superspread mismatch: " + got2);
