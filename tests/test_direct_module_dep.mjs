export let counter = 1;
export const k = 10;
export function inc() { counter++; return counter; }
export class Box { constructor(v) { this.v = v; } get() { return this.v; } }
let hidden = 3;
export { hidden as shown };
export default function () { return "dflt"; }
export var late = (() => 7)();
