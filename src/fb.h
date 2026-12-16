/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CRAB_FB_H
#define CRAB_FB_H

#include "types.h"

struct fb_info {
	u64 base;      /* physical address */
	u32 width;
	u32 height;
	u32 stride;    /* bytes per row */
	u32 bpp;       /* 30 (x2r10g10b10) or 32 (x8r8g8b8) */
};

/* Returns false if the framebuffer format is not supported. */
bool fb_init(const struct fb_info *info);
bool fb_ready(void);
u32 fb_width(void);
u32 fb_height(void);

/* Converts 0xRRGGBB into the native pixel format. */
u32 fb_color(u32 rgb);

void fb_fill(u32 x, u32 y, u32 w, u32 h, u32 color);
/* Packed RGB888 pixels, row after row. */
void fb_blit_rgb(u32 x, u32 y, u32 w, u32 h, const u8 *rgb);
/* One pixel, ignored outside the screen. */
void fb_plot(u32 x, u32 y, u32 color);

#endif
