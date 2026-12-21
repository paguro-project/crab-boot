// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/*
 * Mouse pointer overlay shared by the console and the boot menu: an arrow
 * drawn on top of whatever the panel shows. The panel cannot be read
 * cheaply and the screens below redraw at any time, so the pointer keeps
 * the pixels it covers (save-under) and every drawing path of a screen
 * hides it when it touches the covered area (pointerGuard), then shows it
 * again once done (pointerRestore), reading the new pixels back.
 *
 * fbInit() must have succeeded first.
 */

/* Show places the hotspot at the panel center the first time. */
void pointerShow(bool on);
bool pointerOn(void);
/* Shifts the hotspot by (dx, dy) pixels, clamped to the panel. */
void pointerMove(s32 dx, s32 dy);
/* Hotspot position; false while the pointer is off. */
bool pointerPos(u32 *x, u32 *y);

/* Before drawing the rectangle: hides the pointer if it overlaps. */
void pointerGuard(u32 x, u32 y, u32 w, u32 h);
/* After a drawing path: puts a guarded pointer back. */
void pointerRestore(void);
