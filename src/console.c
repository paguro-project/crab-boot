// SPDX-License-Identifier: GPL-2.0
/*
 * Text console on top of the framebuffer iBoot leaves running.
 *
 * Pixels are written as 32-bit words. boot_args.Video.v_depth is 32
 * (x8r8g8b8) or 30 (x2r10g10b10, still one 32-bit word per pixel): XNU's
 * osfmk/console/video_console.c handles both depths the same way for text.
 * White is all ones and black all zeros in both formats, so the exact
 * pixel format does not matter for M0.
 *
 * When the last row is reached the console wraps back to the top (clearing
 * each row before reuse) instead of scrolling: with the MMU off the
 * framebuffer is Device memory and moving the whole screen is slow.
 */

#include "console.h"
#include "font.h"

#define FG 0xffffffffu
#define BG 0x00000000u

static struct {
	volatile u32 *base;
	u32 width, height;
	u32 stride_px;
	u32 scale;
	u32 cols, rows;
	u32 cx, cy;
	bool ready;
} con;

bool console_ready(void)
{
	return con.ready;
}

static void fill_rect(u32 x, u32 y, u32 w, u32 h, u32 color)
{
	for (u32 j = 0; j < h; j++) {
		volatile u32 *p = con.base + (u64)(y + j) * con.stride_px + x;
		for (u32 i = 0; i < w; i++)
			p[i] = color;
	}
}

static void clear_row(u32 row)
{
	u32 ch = FONT_HEIGHT * con.scale;

	fill_rect(0, row * ch, con.width, ch, BG);
}

bool console_init(const struct fb_info *fb)
{
	if (!fb->base || (fb->bpp != 32 && fb->bpp != 30) ||
	    fb->stride < fb->width * 4)
		return false;

	con.base = (volatile u32 *)(uintptr_t)fb->base;
	con.width = fb->width;
	con.height = fb->height;
	con.stride_px = fb->stride / 4;
	con.scale = fb->width >= 1920 ? 2 : 1;
	con.cols = con.width / (FONT_WIDTH * con.scale);
	con.rows = con.height / (FONT_HEIGHT * con.scale);
	con.cx = 0;
	con.cy = 0;
	con.ready = con.cols && con.rows;
	return con.ready;
}

void console_clear(void)
{
	if (!con.ready)
		return;
	fill_rect(0, 0, con.width, con.height, BG);
	con.cx = 0;
	con.cy = 0;
}

static void draw_glyph(u32 col, u32 row, u8 c)
{
	const u8 *glyph = &font_8x16[c * FONT_HEIGHT];
	u32 s = con.scale;
	u32 x0 = col * FONT_WIDTH * s;
	u32 y0 = row * FONT_HEIGHT * s;

	for (u32 gy = 0; gy < FONT_HEIGHT; gy++) {
		u8 bits = glyph[gy];
		for (u32 sy = 0; sy < s; sy++) {
			volatile u32 *p =
				con.base + (u64)(y0 + gy * s + sy) * con.stride_px + x0;
			for (u32 gx = 0; gx < FONT_WIDTH; gx++) {
				u32 color = (bits & (0x80 >> gx)) ? FG : BG;
				for (u32 sx = 0; sx < s; sx++)
					*p++ = color;
			}
		}
	}
}

static void newline(void)
{
	con.cx = 0;
	con.cy++;
	if (con.cy >= con.rows)
		con.cy = 0;
	clear_row(con.cy);
}

void console_putc(char c)
{
	if (!con.ready)
		return;

	switch (c) {
	case '\n':
		newline();
		return;
	case '\r':
		con.cx = 0;
		return;
	case '\t':
		do
			console_putc(' ');
		while (con.cx % 8);
		return;
	}

	draw_glyph(con.cx, con.cy, (u8)c);
	if (++con.cx >= con.cols)
		newline();
}

void console_write(const char *s)
{
	while (*s)
		console_putc(*s++);
}
