"use types";
import type { Id, Shape } from "./test_types_mod_dep.mjs";
import Base, { type Id as Id2, one, NS, Color, Abs } from "./test_types_mod_dep.mjs";
import type Def from "./test_types_mod_dep.mjs";
import Eq from "./test_types_mod_eq.mjs";
import * as dep from "./test_types_mod_dep.mjs";
export type { Id };
export { type Shape, one as uno };
export declare const nothing: number;
export default abstract class Local {}

function mark(c: any, ctx: any) { return c; }
@mark export class Decorated {}
export @mark class Decorated2 {}

namespace Inner { export const w = 3; }
import W = Inner.w;

const x: Id = 4;
if (one + x !== 5 || NS.v !== 5 || Color.Green !== 1 || W !== 3 || typeof Base !== "function" ||
    dep.one !== 1 || typeof Abs !== "function" || Eq !== 42)
    throw Error("module syntax failed");
console.log("types module OK");
