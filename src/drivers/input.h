// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/*
 * Input event layer (docs-untracked/INPUT-DRIVERS.md §4.1): a static
 * FIFO that decoders push to and consumers (console today, boot menu
 * later) pop from. No heap, no IRQs: a bounded ring in .bss.
 */

enum class InputType : u8 {
	key = 1,    /* code: keymap key code, state: 1 down / 0 up,
		       info: HID usage */
	finger = 2, /* code: contacts now on the pad, state: 1 when any,
		       info: device (raw reports: their length) */
	motion = 3, /* code: contacts, dx/dy: centroid movement in device
		       units, screen orientation (+x right, +y down) */
	button = 4, /* code: 1 = primary (trackpad click), state: 1 down */
};

struct inputEvent {
	InputType type;
	u8 code;
	u8 state;
	u16 info;
	s16 dx; /* motion only */
	s16 dy;
};

constexpr u32 inputRing = 64;

/* Static bounded FIFO; no instances, no heap. */
class InputQueue {
  public:
	static void reset();
	static bool push(const struct inputEvent &e);
	static bool pop(struct inputEvent &e);
	static u32 count();
};