/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CRAB_CONSOLE_H
#define CRAB_CONSOLE_H

#include "types.h"

/* Full-screen text console. fb_init() must have succeeded first. */
bool console_init(void);
/* Colors as 0xRRGGBB; takes effect for text written afterwards. */
void console_set_colors(u32 fg_rgb, u32 bg_rgb);
void console_clear(void);
void console_putc(char c);
void console_write(const char *s);
bool console_ready(void);

#endif
