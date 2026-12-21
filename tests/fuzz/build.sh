#!/bin/bash
# Sanitizer / fuzzer builds with the clang shipped with Visual Studio
# (the mingw gcc has no ASan/UBSan runtime).
#
#   tests/fuzz/build.sh <outdir> [san|fuzz]
#
# <outdir> gets: qjs-san.exe (qjs with ASan+UBSan) and, in 'fuzz' mode, one
# libFuzzer executable per target (fuzz-eval, fuzz-bytecode, fuzz-regexp,
# fuzz-json). Includes Intl/Temporal.
set -e
OUT=${1:?usage: build.sh <outdir> [san|fuzz]}
MODE=${2:-san}
cd "$(dirname "$0")/../.."
LLVM="/c/Program Files/Microsoft Visual Studio/2022/Professional/VC/Tools/Llvm/x64/bin"
CC="$LLVM/clang.exe"
mkdir -p "$OUT/obj/src/builtins" "$OUT/obj/src/debug" "$OUT/obj/intl" "$OUT/obj/temporal"

SAN="-fsanitize=address,undefined -fno-sanitize=function,vptr"
RT="$LLVM/../lib/clang/19/lib/windows/clang_rt.builtins-x86_64.lib"
[ "$MODE" = fuzz ] && COV="-fsanitize=fuzzer-no-link"
CFLAGS="$COV -g -O1 -fno-omit-frame-pointer -fwrapv -w -I. $SAN \
  -include tests/fuzz/shim.h -DCONFIG_TEMPORAL_INTL -D_GNU_SOURCE -DCONFIG_VERSION=\"\\\"san\\\"\" \
  -D_CRT_SECURE_NO_WARNINGS -D_CRT_NONSTDC_NO_WARNINGS"

LIB_SRCS="quickjs.c quickjs-pal.c dtoa.c libregexp.c libunicode.c cutils.c
  $(ls src/builtins/*.c | grep -v json.c) src/debug/dump.c src/debug/memusage.c
  $(ls intl/*.c temporal/*.c)"
QJS_SRCS="qjs.c repl.c quickjs-libc.c quickjs-libc-pal.c run-test262.c zip.c"

obj() { echo "$OUT/obj/${1%.c}.o"; }
compile() { "$CC" $CFLAGS "$@"; }
export -f compile obj; export CC CFLAGS OUT

echo "$LIB_SRCS $QJS_SRCS" | tr ' ' '\n' | grep . | \
  xargs -P8 -I{} bash -c '"$CC" $CFLAGS -c {} -o "$OUT/obj/$(echo {} | sed "s/\.c$/.o/")" || exit 255'

LIB_OBJS=$(for f in $LIB_SRCS; do obj $f; done)
QJS_OBJS=$(for f in qjs.c repl.c quickjs-libc.c quickjs-libc-pal.c; do obj $f; done)
T262_OBJS=$(for f in run-test262.c zip.c quickjs-libc.c quickjs-libc-pal.c; do obj $f; done)
"$CC" $SAN -o "$OUT/qjs-san.exe" $QJS_OBJS $LIB_OBJS "$RT"
echo "built $OUT/qjs-san.exe"
"$CC" $SAN -o "$OUT/run-test262-san.exe" $T262_OBJS $LIB_OBJS "$RT"
echo "built $OUT/run-test262-san.exe"

if [ "$MODE" = fuzz ]; then
  "$CC" $CFLAGS -c tests/fuzz/mkseeds.c -o "$OUT/obj/mkseeds.o"
  "$CC" $SAN -o "$OUT/mkseeds.exe" "$OUT/obj/mkseeds.o" $LIB_OBJS "$RT"
  for t in eval bytecode regexp json; do
    "$CC" $CFLAGS -DFUZZ_TARGET_$t -c tests/fuzz/fuzz.c -o "$OUT/obj/fuzz-$t.o"
    "$CC" $SAN -fsanitize=fuzzer -o "$OUT/fuzz-$t.exe" "$OUT/obj/fuzz-$t.o" $LIB_OBJS "$RT"
    echo "built $OUT/fuzz-$t.exe"
  done
fi
