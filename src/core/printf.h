// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

using vaList = __builtin_va_list;

int vsnprintf(char *buf, sizeT size, const char *fmt, vaList ap);
[[gnu::format(printf, 3, 4)]] int snprintf(char *buf, sizeT size,
					   const char *fmt, ...);
[[gnu::format(printf, 1, 2)]] int printf(const char *fmt, ...);