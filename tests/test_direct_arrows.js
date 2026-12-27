"use types";
const out = [];
const id = <T>(x: T): T => x;
const f3 = (x: number): number => x + 1;
const f4 = async (x: number) => x;
const f6 = async <T,>(x: T) => x;
const f7 = async x => x, f8 = async (a, b = 2) => a + b;
out.push(id(3), f3(1), typeof f4, typeof f6);
Promise.all([f4(1), f6(2), f7(4), f8(1)]).then(v => { out.push(v.join("")); { if (out.join() !== "3,2,function,function,1243") throw Error("arrows: " + out.join()); print("arrows OK"); }; });
