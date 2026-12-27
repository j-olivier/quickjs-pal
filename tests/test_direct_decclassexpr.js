"use types";
function d(c, ctx) { c.tagged = ctx.kind + ":" + String(ctx.name); return c; }
let C = @d class { };
if (C.tagged !== "class:undefined") throw new Error("anon " + C.tagged);
const E = (@d class Q { });
if (E.tagged !== "class:Q") throw new Error("named " + E.tagged);
print("decorated class expressions OK");
