"use types";
namespace A { export var x = 1; export function f() { return x; } }
namespace A { export var y = 2; export function g() { return x + y + f(); } }
if (A.g() !== 4) throw new Error("reopen " + A.g());
console.log("namespace reopen OK");
