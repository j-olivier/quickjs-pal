var log=[];
function mk(n){return {[Symbol.dispose](){log.push("d"+n);}};}
function mka(n){return {[Symbol.asyncDispose](){log.push("a"+n);}};}
for (using x = mk(1), y = mk(2); log.length < 3; log.push("i")) { log.push("b"); }
for (using x = mk(3);;) { log.push("c"); break; }
function f(){ for (using x = mk(4);;) { return 1; } }
f();
async function g() {
  for (await using x of [mka(5), mka(6)]) { log.push("e"); }
  for (await using x = mka(7);;) { log.push("g"); break; }
}
g().then(function () {
  var want = "b,i,b,i,d2,d1,c,d3,d4,e,a5,e,a6,g,a7";
  if (log.join() !== want) throw Error("for using: " + log.join());
  print("ok");
});
