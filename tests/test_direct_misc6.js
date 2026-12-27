var log=[];
function mk(n){return {[Symbol.dispose](){log.push("d"+n);}};}
for (using x of [mk(1),mk(2)]) { log.push("b"); if (0) break; }
for (using x of [mk(3),mk(4)]) { log.push("c"); continue; }
for (using x of [mk(5),mk(6)]) { log.push("e"); break; }
function f(){ for (using x of [mk(7)]) return 1; }
f();
var want="b,d1,b,d2,c,d3,c,d4,e,d5,d7"; if (log.join() !== want) throw Error("for using: "+log.join()); print("ok");
