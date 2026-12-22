// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/*
 * Verbose boot ("-v" in the boot arguments, or a crabVerbose build): a
 * text console instead of the boot screen, with the CPU state, the boot
 * arguments, the ADT, and the USB and input bring-ups as they happen,
 * like macOS verbose boot. The arrows, the trackpad and the mouse scroll
 * it; Tab calls `openMenu`. Never returns.
 */

struct bootArgs;
struct wdtState;

[[noreturn]] void verboseBoot(const struct bootArgs *ba, const char *version,
			      u64 loadBase, const struct wdtState *wdt,
			      void (*openMenu)(const struct bootArgs *ba));
