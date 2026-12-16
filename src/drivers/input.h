/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CRAB_INPUT_H
#define CRAB_INPUT_H

#include "types.h"

/*
 * Input event layer (docs-untracked/INPUT-DRIVERS.md §4.1): a static
 * FIFO that decoders push to and consumers (console today, boot menu
 * later) pop from. No heap, no IRQs: a bounded ring in .bss.
 */

#define INPUT_KEY 1    /* code: keymap key code, state: 1 down / 0 up */
#define INPUT_FINGER 2 /* code: finger slot, state: 1 contact / 0 lift */
#define INPUT_MOTION 3 /* info: dx << 16 | dy (trackpad scroll/move) */

struct input_event {
	u8 type;
	u8 code;
	u8 state;
	u16 info;
};

#define INPUT_RING 64

void input_reset(void);
bool input_push(const struct input_event *e);
bool input_pop(struct input_event *e);
u32 input_count(void);

#endif