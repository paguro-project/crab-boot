// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "entries.h"

struct menuHooks {
	/* One non-blocking pass over the input devices into the input
	 * ring (see input.h). */
	void (*pump)(void);
	/* Discovers the entries again (R key). */
	void (*scan)(struct bootScan &out);
};

/*
 * Boot menu: the entries in `scan`, chosen with the arrow keys and Enter
 * or with the pointer (hover highlights, a click selects). R scans again.
 * Selecting an entry only says what it is: nothing is loaded yet. Takes
 * over the whole panel and never returns. fbInit() must have succeeded.
 */
[[noreturn]] void menuRun(const char *version, const struct menuHooks &hooks,
			  bool pointer);
