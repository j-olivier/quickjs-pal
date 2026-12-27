"use types";
import K from "./test_direct_modforms_cls.mjs";
import * as E from "./test_direct_modforms_eq.mjs";
import E2 = require("./test_direct_modforms_eq.mjs");
export type T = number; export interface I { a: number }
export declare function g(): void;
export enum En { X, Y } export const enum Ce { P = 3 }
export namespace NS { export const z = 9; }
import Q = NS.z;
const r = [K.v, typeof E, E2.default.v, Q, En.Y, NS.z, Ce.P].join();
if (r !== "5,object,4,9,1,9,3") throw Error("modforms: " + r);
print("modforms OK");
