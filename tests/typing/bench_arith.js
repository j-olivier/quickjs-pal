/* arithmetic-heavy loops where operand types are statically inferable */
function t(name, f) {
    var t0 = Date.now();
    var r = f();
    console.log(name.padEnd(14), String(Date.now() - t0).padStart(6), "ms", r);
}
t("int add/sub", function () {
    var s = 0;
    for (var i = 0; i < 30000000; i++) { s = (s + i) | 0; s = (s - 3) | 0; }
    return s;
});
t("int mul", function () {
    var s = 1;
    for (var i = 0; i < 30000000; i++) { s = (s * 3 + 1) | 0; }
    return s;
});
t("float mul/div", function () {
    var s = 0.5;
    for (var i = 0; i < 30000000; i++) { s = s * 1.0000001 / 1.0000001 + 0.25 - 0.25; }
    return s;
});
t("const typed", function () {
    const a = 3, b = 4;
    var s = 0;
    for (var i = 0; i < 30000000; i++) { s = (s + a * b) | 0; }
    return s;
});
t("typed add/sub", function () {
    var s = 0;
    for (var i = 0; i < 30000000; i++) { s = ((s|0) + (i|0)) | 0; s = ((s|0) - 3) | 0; }
    return s;
});
t("typed mul", function () {
    var s = 1;
    for (var i = 0; i < 30000000; i++) { s = ((s|0) * 3 + 1) | 0; }
    return s;
});
