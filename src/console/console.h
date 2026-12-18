// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/* Full-screen text console. fbInit() must have succeeded first. */
bool consoleInit(void);
/* Colors as 0xRRGGBB; takes effect for text written afterwards. */
void consoleSetColors(u32 fgRgb, u32 bgRgb);
/*
 * Blends the Paguro logo into the top-right corner over the background
 * color and reserves its width on the right, so text never overlaps it.
 * Call before consoleInit.
 */
void consoleSetLogo(bool on);
void consoleClear(void);
void consolePutc(char c);
void consoleWrite(const char *s);
/*
 * Brings the panel up to date with the output. Scrolling output is
 * redrawn in batches, so call this before any wait (polling loops,
 * timeouts, halting) to show the last lines.
 */
void consoleFlush(void);
bool consoleReady(void);
/*
 * less-like navigation: moves the viewport by `lines` rows (negative for
 * up). While the viewport sits at the bottom new output follows and
 * scrolls; moving up detaches it until the bottom is reached again.
 */
void consoleScrollBy(s32 lines);

