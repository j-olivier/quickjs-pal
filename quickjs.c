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

#include "src/core/malloc.c"
#include "src/core/runtime.c"
#include "src/core/atom.c"
#include "src/core/class.c"
#include "src/core/string.c"
#include "src/core/shape.c"
#include "src/core/gc.c"
#include "src/core/exception.c"
#include "src/core/property.c"
#include "src/core/bigint.c"
#include "src/core/convert.c"
#include "src/core/print.c"
#include "src/core/operator.c"
#include "src/vm/vm_helpers.c"
#include "src/vm/interpreter.c"
#include "src/vm/generator.c"
#include "src/compiler/lexer.c"
#include "src/compiler/emit.c"
#include "src/compiler/types.c"
#include "src/compiler/parse_expr.c"
#include "src/compiler/parse_stmt.c"
#include "src/vm/module.c"
#include "src/compiler/parse_module.c"
#include "src/compiler/funcdef.c"
#include "src/debug/dump_compiler.c"
#include "src/compiler/resolve.c"
#include "src/compiler/compile.c"
#include "src/vm/serialize.c"
#include "src/core/cfunction.c"
#include "src/builtins/json.c"
