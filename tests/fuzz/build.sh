#!/bin/bash
# Sanitizer / fuzzer builds with the clang shipped with Visual Studio
# (the mingw gcc has no ASan/UBSan runtime).
#
#   tests/fuzz/build.sh <outdir> [san|fuzz]
#
# <outdir> gets: qjs-san.exe (qjs with ASan+UBSan) and, in 'fuzz' mode, one
# libFuzzer executable per target (fuzz-eval, fuzz-bytecode, fuzz-regexp,
# fuzz-json, fuzz-regverify, fuzz-stack2reg). Includes Intl/Temporal.
set -e
OUT=${1:?usage: build.sh <outdir> [san|fuzz]}
MODE=${2:-san}
cd "$(dirname "$0")/../.."
LLVM="/c/Program Files/Microsoft Visual Studio/2022/Professional/VC/Tools/Llvm/x64/bin"
CC="$LLVM/clang.exe"
mkdir -p "$OUT/obj" "$OUT/gen"
[ -x ./qjsc.exe ] || { echo "build qjsc.exe first (make qjsc.exe)"; exit 1; }
./qjsc.exe -s -c -o "$OUT/gen/repl.c" -m src/tools/repl.js

SAN="-fsanitize=address,undefined -fno-sanitize=function,vptr"
RT="$LLVM/../lib/clang/19/lib/windows/clang_rt.builtins-x86_64.lib"
[ "$MODE" = fuzz ] && COV="-fsanitize=fuzzer-no-link"
CFLAGS="$COV -g -O1 -fno-omit-frame-pointer -fwrapv -w -Isrc $SAN \
  -include tests/fuzz/shim.h -DCONFIG_TEMPORAL_INTL -D_GNU_SOURCE -DCONFIG_VERSION=\"\\\"san\\\"\" \
  -D_CRT_SECURE_NO_WARNINGS -D_CRT_NONSTDC_NO_WARNINGS -D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH"

LIB_SRCS="src/quickjs.cpp src/pal/pal.cpp src/util/dtoa.cpp src/regexp/libregexp.cpp src/unicode/libunicode.cpp src/util/cutils.cpp
  $(ls src/builtins/*.cpp | grep -v json.cpp) src/debug/dump.cpp src/debug/memusage.cpp
  src/vm/regcode.cpp src/vm/reginst.cpp src/vm/regverify.cpp src/compiler/ir.cpp src/compiler/stack2reg.cpp src/compiler/regopt.cpp src/compiler/regtype.cpp
  $(ls src/builtins/intl/*.cpp src/builtins/temporal/*.cpp)"
QJS_SRCS="src/tools/qjs.cpp $OUT/gen/repl.c src/libc/libc.cpp src/libc/libc-pal.cpp src/tools/run-test262.cpp src/tools/zip.cpp"

obj() { local b=${1%.cpp}; b=${b%.c}; echo "$OUT/obj/${b#$OUT/}.o"; }
compile() { "$CC" $CFLAGS "$@"; }
export -f compile obj; export CC CFLAGS OUT

echo "$LIB_SRCS $QJS_SRCS" | tr ' ' '\n' | grep . | \
  xargs -P8 -I{} bash -c 'case {} in *.cpp) X="-std=gnu++17 -fno-exceptions -fno-rtti -D_GLIBCXX_ASSERTIONS";; *) X="";; esac; f={}; b=${f%.cpp}; b=${b%.c}; o="$OUT/obj/${b#$OUT/}.o"; mkdir -p "$(dirname "$o")"; "$CC" $CFLAGS $X -c {} -o "$o" || exit 255'

LIB_OBJS=$(for f in $LIB_SRCS; do obj $f; done)
QJS_OBJS=$(for f in src/tools/qjs.cpp $OUT/gen/repl.c src/libc/libc.cpp src/libc/libc-pal.cpp; do obj $f; done)
T262_OBJS=$(for f in src/tools/run-test262.cpp src/tools/zip.cpp src/libc/libc.cpp src/libc/libc-pal.cpp; do obj $f; done)
"$CC" $SAN -o "$OUT/qjs-san.exe" $QJS_OBJS $LIB_OBJS "$RT"
echo "built $OUT/qjs-san.exe"
"$CC" $SAN -o "$OUT/run-test262-san.exe" $T262_OBJS $LIB_OBJS "$RT"
echo "built $OUT/run-test262-san.exe"

if [ "$MODE" = fuzz ]; then
  "$CC" $CFLAGS -std=gnu++17 -fno-exceptions -fno-rtti -c tests/fuzz/mkseeds.cpp -o "$OUT/obj/mkseeds.o"
  "$CC" $SAN -o "$OUT/mkseeds.exe" "$OUT/obj/mkseeds.o" $LIB_OBJS "$RT"
  for t in eval bytecode regexp json; do
    "$CC" $CFLAGS -std=gnu++17 -fno-exceptions -fno-rtti -DFUZZ_TARGET_$t -c tests/fuzz/fuzz.cpp -o "$OUT/obj/fuzz-$t.o"
    "$CC" $SAN -fsanitize=fuzzer -o "$OUT/fuzz-$t.exe" "$OUT/obj/fuzz-$t.o" $LIB_OBJS "$RT"
    echo "built $OUT/fuzz-$t.exe"
  done
  # the verifier fuzzer needs only the register VM sources, not the engine
  VSRC="src/vm/regcode.cpp src/vm/reginst.cpp src/vm/regverify.cpp"
  VOBJS=""
  for f in $VSRC; do
    o="$OUT/obj/$(basename ${f%.cpp}).rv.o"
    "$CC" $CFLAGS -std=gnu++17 -fno-exceptions -fno-rtti -c $f -o "$o"; VOBJS="$VOBJS $o"
  done
  "$CC" $CFLAGS -std=gnu++17 -fno-exceptions -fno-rtti -c tests/fuzz/fuzz_regverify.cpp -o "$OUT/obj/fuzz-regverify.o"
  "$CC" $SAN -fsanitize=fuzzer -o "$OUT/fuzz-regverify.exe" "$OUT/obj/fuzz-regverify.o" $VOBJS "$RT"
  echo "built $OUT/fuzz-regverify.exe"
  # the converter fuzzer: converter, IR builder and verifier, no engine
  CSRC="src/compiler/stack2reg.cpp src/compiler/ir.cpp"
  COBJS="$VOBJS"
  for f in $CSRC; do
    o="$OUT/obj/$(basename ${f%.cpp}).s2r.o"
    "$CC" $CFLAGS -std=gnu++17 -fno-exceptions -fno-rtti -c $f -o "$o"; COBJS="$COBJS $o"
  done
  "$CC" $CFLAGS -std=gnu++17 -fno-exceptions -fno-rtti -c tests/fuzz/fuzz_stack2reg.cpp -o "$OUT/obj/fuzz-stack2reg.o"
  "$CC" $SAN -fsanitize=fuzzer -o "$OUT/fuzz-stack2reg.exe" "$OUT/obj/fuzz-stack2reg.o" $COBJS "$RT"
  echo "built $OUT/fuzz-stack2reg.exe"
fi
