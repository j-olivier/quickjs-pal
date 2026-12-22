/*
 * QuickJS Javascript Engine
 *
 * internal header shared by all the implementation fragments
 *
 * Copyright (c) 2017-2025 Fabrice Bellard
 * Copyright (c) 2017-2025 Charlie Gordon
 *
 * See quickjs.c for the license.
 */
#ifndef QUICKJS_INTERNAL_H
#define QUICKJS_INTERNAL_H

#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>
#include <inttypes.h>
#include <string.h>
#include "util/jsassert.h"
#include <math.h>

#include "util/cutils.h"
#include "util/span.h"
#include "util/list.h"
#include "quickjs.h"
#include "regexp/libregexp.h"
#include "unicode/libunicode.h"
#include "util/dtoa.h"
#include "pal/pal.h"
#ifndef JS_NO_PAL_OVERRIDES
#include "pal/overrides.h"
#endif

#include "core/types.h"
#include "core/shared.h"
#include "core/inline.h"

#endif /* QUICKJS_INTERNAL_H */
