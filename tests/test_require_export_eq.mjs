"use types";
import F = require("./mod_export_eq.mjs");
import P = require("./mod_export_plain.mjs");
if (F() !== 42) throw new Error("export= " + typeof F);
if (P.a !== 1) throw new Error("plain");
print("require OK");
