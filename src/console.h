/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CRAB_CONSOLE_H
#define CRAB_CONSOLE_H

#include "types.h"

struct fb_info {
	u64 base;      /* physical address */
	u32 width;
	u32 height;
	u32 stride;    /* bytes per row */
	u32 bpp;
};

/* Returns false if the framebuffer format is not supported (depth 30 or 32). */
bool console_init(const struct fb_info *fb);
void console_clear(void);
void console_putc(char c);
void console_write(const char *s);
bool console_ready(void);

#endif
