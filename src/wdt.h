/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CRAB_WDT_H
#define CRAB_WDT_H

#include "types.h"

#define WDT_COUNT 3

struct wdt_state {
	bool touched;          /* false if the block was not accessed */
	u32 cur[WDT_COUNT];
	u32 bite[WDT_COUNT];
	u32 ctrl[WDT_COUNT];
};

/*
 * Disable the SoC watchdogs left armed by iBoot, saving their previous
 * state in *before. Only acts on Apple CPUs (it would fault elsewhere,
 * e.g. under QEMU).
 */
void wdt_disable(struct wdt_state *before);
void wdt_print(const struct wdt_state *before);

#endif
