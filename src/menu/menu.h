// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "entries.h"
#include "notice.h"

struct menuHooks {
	/* One non-blocking pass over the input devices into the input
	 * ring (see input.h). */
	void (*pump)(void);
	/* Discovers the entries again (R key). */
	void (*scan)(struct bootScan &out);
	/* Starts kernel `ref` (bootEntry::ref). Returns only on failure,
	 * after saying why with menuNotice. */
	void (*boot)(u32 ref);
	/* Asks iBoot to start macOS install `ref` and restarts. Returns
	 * only on failure, after saying why with menuNotice. */
	void (*bootMacos)(u32 ref);
};

/* menuNotice (notice.h): while menuRun runs, the notice area under the
 * entries shows it; `warn` draws the first line in the accent color. */

/*
 * Boot menu: the entries in `scan`, chosen with the arrow keys and Enter
 * or with the pointer (hover highlights, a click selects). R scans again.
 * Selecting a kernel calls hooks.boot; selecting macOS explains Apple's
 * startup picker. Takes over the whole panel and never returns (a
 * started kernel does not come back). fbInit() must have succeeded.
 * `first`, when set, is the scan to start with (the boot already did
 * it); otherwise the menu scans first.
 */
[[noreturn]] void menuRun(const char *version, const struct menuHooks &hooks,
			  bool pointer, const struct bootScan *first = nullptr);
