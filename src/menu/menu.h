// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "entries.h"

struct menuHooks {
	/* One non-blocking pass over the input devices into the input
	 * ring (see input.h). */
	void (*pump)(void);
	/* Discovers the entries again (R key). */
	void (*scan)(struct bootScan &out);
	/* Starts kernel `ref` (bootEntry::ref). Returns only on failure,
	 * after saying why with menuNotice. */
	void (*boot)(u32 ref);
};

/* Shows two lines in the notice area (progress, errors) while the menu
 * runs; `warn` draws the first one in the accent color. */
void menuNotice(bool warn, const char *l1, const char *l2);

/*
 * Boot menu: the entries in `scan`, chosen with the arrow keys and Enter
 * or with the pointer (hover highlights, a click selects). R scans again.
 * Selecting a kernel calls hooks.boot; selecting macOS explains Apple's
 * startup picker. Takes over the whole panel and never returns (a
 * started kernel does not come back). fbInit() must have succeeded.
 */
[[noreturn]] void menuRun(const char *version, const struct menuHooks &hooks,
			  bool pointer);
