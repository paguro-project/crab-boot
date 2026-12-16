/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CRAB_UI_H
#define CRAB_UI_H

#include "types.h"

/*
 * Boot screen: logo, name and version, a progress bar and one status line.
 * fb_init() must have succeeded first.
 */
void ui_init(const char *version);
/* percent is clamped to 0..100. */
void ui_status(u32 percent, const char *fmt, ...) __printf(2, 3);
/* Turns the bar and the status line red. */
void ui_fail(const char *fmt, ...) __printf(1, 2);
/* Small dim line at the bottom of the screen (hints, not progress). */
void ui_footer(const char *fmt, ...) __printf(1, 2);

#endif
