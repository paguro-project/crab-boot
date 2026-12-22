// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/*
 * One stage of the graphical boot (main.cpp runs them in order). The
 * front end on screen shows `title` while it runs and the progress bar
 * at `percent` once it is done. `run` returns null, or why the boot
 * cannot go on (shown as a failure; nothing runs after it).
 */
struct bootArgs;

struct bootStep {
	const char *title;
	u32 percent;
	const char *(*run)(const struct bootArgs *ba);
};
