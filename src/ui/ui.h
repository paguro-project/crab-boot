// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/*
 * Boot screen: logo, name and version, a progress bar and one status line.
 * fbInit() must have succeeded first.
 */
void uiInit(const char *version);
/* percent is clamped to 0..100. */
[[gnu::format(printf, 2, 3)]] void uiStatus(u32 percent, const char *fmt, ...);
/* Turns the bar and the status line red. */
[[gnu::format(printf, 1, 2)]] void uiFail(const char *fmt, ...);
/* Small dim line at the bottom of the screen (hints, not progress). */
[[gnu::format(printf, 1, 2)]] void uiFooter(const char *fmt, ...);

