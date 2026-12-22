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
#include "internal.h"
#include "core/proto.h"

#include "core/malloc.cpp"
#include "core/runtime.cpp"
#include "core/atom.cpp"
#include "core/class.cpp"
#include "core/string.cpp"
#include "core/shape.cpp"
#include "core/gc.cpp"
#include "core/exception.cpp"
#include "core/property.cpp"
#include "core/bigint.cpp"
#include "core/convert.cpp"
#include "core/print.cpp"
#include "core/operator.cpp"
#include "vm/vm_helpers.cpp"
#include "vm/interpreter.cpp"
#include "vm/reginterp.cpp"
#include "vm/generator.cpp"
#include "compiler/lexer.cpp"
#include "compiler/emit.cpp"
#include "compiler/types.cpp"
#include "compiler/parse_expr.cpp"
#include "compiler/parse_stmt.cpp"
#include "vm/module.cpp"
#include "compiler/parse_module.cpp"
#include "compiler/funcdef.cpp"
#include "debug/dump_compiler.cpp"
#include "compiler/resolve.cpp"
#include "compiler/direct.cpp"
#include "compiler/compile.cpp"
#include "vm/serialize.cpp"
#include "core/cfunction.cpp"
#include "builtins/json.cpp"
