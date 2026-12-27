const out = [];
function f1() { return {arguments}; }
function f2() { var arguments; return arguments.length; }
function f3() { var arguments = 5; return arguments; }
function f4() { var {arguments} = {arguments: 9}; return arguments; }
function f5() { [arguments] = [7]; return arguments; }
function f6() { var eval = 3; return eval + 1; }
function f7() { ({eval} = {eval: 8}); return eval; }
function f8() { let {a, ...arguments} = {a: 1, b: 2}; return arguments.b; }
out.push(f1(1, 2).arguments.length, f2(1, 2, 3), f3(), f4(), f5(), f6(), f7(), f8());
if (out.join() !== "2,3,5,9,7,4,8,2") throw Error("argsnames: " + out.join());
print("argsnames OK");
