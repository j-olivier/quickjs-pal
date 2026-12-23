"use types";
export const one = 1;
export type Id = number;
export interface Shape { size: number }
export default class Base {}
export abstract class Abs { abstract f(): number; }
export namespace NS { export const v = 5; }
export declare const ambient: number;
export enum Color { Red, Green }
