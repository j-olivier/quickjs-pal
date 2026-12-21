/*
 * QuickJS Javascript Engine
 *
 * Copyright (c) 2017-2025 Fabrice Bellard
 * Copyright (c) 2017-2025 Charlie Gordon
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */
#include "src/internal.h"
#include "src/core/proto.h"

#include "src/core/malloc.cpp"
#include "src/core/runtime.cpp"
#include "src/core/atom.cpp"
#include "src/core/class.cpp"
#include "src/core/string.cpp"
#include "src/core/shape.cpp"
#include "src/core/gc.cpp"
#include "src/core/exception.cpp"
#include "src/core/property.cpp"
#include "src/core/bigint.cpp"
#include "src/core/convert.cpp"
#include "src/core/print.cpp"
#include "src/core/operator.cpp"
#include "src/vm/vm_helpers.cpp"
#include "src/vm/interpreter.cpp"
#include "src/vm/generator.cpp"
#include "src/compiler/lexer.cpp"
#include "src/compiler/emit.cpp"
#include "src/compiler/types.cpp"
#include "src/compiler/parse_expr.cpp"
#include "src/compiler/parse_stmt.cpp"
#include "src/vm/module.cpp"
#include "src/compiler/parse_module.cpp"
#include "src/compiler/funcdef.cpp"
#include "src/debug/dump_compiler.cpp"
#include "src/compiler/resolve.cpp"
#include "src/compiler/compile.cpp"
#include "src/vm/serialize.cpp"
#include "src/core/cfunction.cpp"
#include "src/builtins/json.cpp"
