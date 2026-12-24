var o = { *g(){ yield 1; yield 2; }, async a(){ return 5; }, async *ag(){ yield 3; }, async [Symbol.asyncDispose](){}, *[Symbol.iterator](){ yield 9; }, get x(){return 1}, async: 4, get: 5 };
var got = JSON.stringify([[...o.g()], [...o], o.x, o.async, o.get, o.a() instanceof Promise, typeof o.ag().next, o.ag()[Symbol.asyncIterator] !== undefined]);
if (got !== '[[1,2],[9],1,4,5,true,"function",true]') throw Error("objmethods mismatch: " + got);
