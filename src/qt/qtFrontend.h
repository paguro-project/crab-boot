// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "bootArgs.h"
#include "bootStep.h"
#include "entries.h"

/*
 * The QML front end (docs/QT.md): the boot screen, the menu, the kernel
 * loading and the boot log drawn by Qt Quick, around crab-boot's stages
 * and hooks. A Qt build has no other screens.
 */
struct qtFrontendHooks {
	/* One non-blocking pass over the input devices into the ring. */
	void (*pump)(void);
	/* Discovers the entries again (R). */
	void (*scan)(struct bootScan &out);
	/* A trackpad or mouse is present. */
	bool (*pointer)(void);
	/* Reads kernel `ref` (bootEntry::ref) into RAM; false after
	 * saying why with menuNotice. */
	bool (*load)(u32 ref);
	/* Asks iBoot to start macOS install `ref` on the next boot; false
	 * after saying why with menuNotice. */
	bool (*macos)(u32 ref);
	/* Starts the loaded kernel, or restarts into the chosen macOS;
	 * does not return. */
	void (*start)(void);
	/* Powers the machine off; returns only when it cannot: why. */
	const char *(*powerOff)(void);
};

/*
 * Runs `steps` with their progress on the QML boot screen, then the menu
 * on `scan` (filled by the last stage, or by the caller when there is
 * none), and starts the kernel chosen once it is loaded. `showLog` opens
 * the boot log (bootLog.h) from the start. Returns only when Qt cannot
 * run here (no stage ran, the reason is in the boot log).
 */
void qtFrontendRun(const struct bootArgs *ba, const char *version,
		   const struct bootStep *steps, u32 count,
		   struct bootScan &scan, const struct qtFrontendHooks &hooks,
		   bool showLog);
