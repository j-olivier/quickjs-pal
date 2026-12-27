"use types";
function f() { let a!: number, b!: string; a = 1; var c!: any; const k = 2; return a + k; }
if (f() !== 3) throw new Error("definite"); console.log("definite OK");
