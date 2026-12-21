// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

struct fbInfo {
	u64 base;      /* physical address */
	u32 width;
	u32 height;
	u32 stride;    /* bytes per row */
	u32 bpp;       /* 30 (x2r10g10b10) or 32 (x8r8g8b8) */
};

/* Returns false if the framebuffer format is not supported. */
bool fbInit(const struct fbInfo *info);
bool fbReady(void);
u32 fbWidth(void);
u32 fbHeight(void);

/* Converts 0xRRGGBB into the native pixel format. */
u32 fbColor(u32 rgb);

void fbFill(u32 x, u32 y, u32 w, u32 h, u32 color);
/* Packed RGB888 pixels, row after row. */
void fbBlitRgb(u32 x, u32 y, u32 w, u32 h, const u8 *rgb);
/* One pixel, ignored outside the screen. */
void fbPlot(u32 x, u32 y, u32 color);
/*
 * Copies a w x h block of native pixels (fbColor values, `w` per row) to
 * (x, y). Rows go out as 64-bit stores where the address allows it: half
 * the bus transactions of per-pixel writes on uncached memory.
 */
void fbBlit(u32 x, u32 y, u32 w, u32 h, const u32 *px);
/*
 * Reads a w x h block of native pixels back into `px` (`w` per row), the
 * counterpart of fbBlit. Uncached reads are slow: keep blocks small.
 */
void fbRead(u32 x, u32 y, u32 w, u32 h, u32 *px);
