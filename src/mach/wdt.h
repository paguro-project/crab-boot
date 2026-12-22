// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

constexpr u32 wdtCount = 3;

struct wdtState {
	bool touched;          /* false if the block was not accessed */
	u32 cur[wdtCount];
	u32 bite[wdtCount];
	u32 ctrl[wdtCount];
};

/*
 * Disable the SoC watchdogs left armed by iBoot, saving their previous
 * state in *before. Only acts on Apple CPUs (it would fault elsewhere,
 * e.g. under QEMU).
 */
void wdtDisable(struct wdtState *before);
void wdtPrint(const struct wdtState *before);

/*
 * Restarts the machine through WD1, which "triggers a normal machine
 * reset" (WD0 resets into recovery mode), as drivers/watchdog/apple_wdt.c
 * apple_wdt_restart does. Does not return.
 */
[[noreturn]] void wdtRestart(void);
