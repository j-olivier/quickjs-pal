var out = [];
var srcs = [
 "var iv = 1; iv + 1", "let il = 2; il", "function ifn(){ return 3 } ifn()", "'use strict'; var sv = 4; sv",
 "var iv = 5; iv", "1; if (true) { 2 }", "typeof iv", "this === globalThis", "class IC { x = 1 }; new IC().x",
 "for (var q of [1,2]) q", "try { null.x } catch (e) { e.name }",
];
for (var s of srcs) { try { out.push(String((0, eval)(s))); } catch (e) { out.push('E:' + e.name); } }
if (out.join('|') !== '2|2|3|4|5|2|number|true|1|2|TypeError') throw Error('indirect eval mismatch: ' + out.join('|'));
