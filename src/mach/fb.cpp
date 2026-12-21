// SPDX-License-Identifier: GPL-2.0
/*
 * Drawing primitives on the framebuffer iBoot leaves running.
 *
 * Pixels are 32-bit words. bootArgs.Video.vDepth is 32 (x8r8g8b8) or 30
 * (x2r10g10b10): XNU's osfmk/console/videoConsole.c handles both, and the
 * M1 hands over depth 30. Colors are given as 0xRRGGBB and converted once
 * with fbColor(); 8-bit channels are widened to 10 bits by replicating the
 * top bits, so 0xff maps to 0x3ff.
 *
 * With the MMU off the framebuffer is Device memory: every store goes out
 * on its own, so callers should avoid redrawing more than needed.
 */

#include "fb.h"

static struct {
	volatile u32 *base;
	u32 width, height;
	u32 stridePx;
	bool tenBit;
	bool ready;
} fb;

bool fbInit(const struct fbInfo *info)
{
	if (!info->base || (info->bpp != 32 && info->bpp != 30) ||
	    info->stride < info->width * 4 || !info->width || !info->height)
		return false;

	fb.base = (volatile u32 *)(uintptrT)info->base;
	fb.width = info->width;
	fb.height = info->height;
	fb.stridePx = info->stride / 4;
	fb.tenBit = info->bpp == 30;
	fb.ready = true;
	return true;
}

bool fbReady(void)
{
	return fb.ready;
}

u32 fbWidth(void)
{
	return fb.width;
}

u32 fbHeight(void)
{
	return fb.height;
}

static inline u32 pack(u32 r, u32 g, u32 b)
{
	if (fb.tenBit)
		return ((r << 2 | r >> 6) << 20) | ((g << 2 | g >> 6) << 10) |
		       (b << 2 | b >> 6);
	return r << 16 | g << 8 | b;
}

u32 fbColor(u32 rgb)
{
	return pack((rgb >> 16) & 0xff, (rgb >> 8) & 0xff, rgb & 0xff);
}

void fbFill(u32 x, u32 y, u32 w, u32 h, u32 color)
{
	if (!fb.ready || x >= fb.width || y >= fb.height)
		return;
	if (w > fb.width - x)
		w = fb.width - x;
	if (h > fb.height - y)
		h = fb.height - y;

	for (u32 j = 0; j < h; j++) {
		volatile u32 *p = fb.base + (u64)(y + j) * fb.stridePx + x;
		for (u32 i = 0; i < w; i++)
			p[i] = color;
	}
}

void fbBlitRgb(u32 x, u32 y, u32 w, u32 h, const u8 *rgb)
{
	if (!fb.ready || x + w > fb.width || y + h > fb.height)
		return;

	for (u32 j = 0; j < h; j++) {
		volatile u32 *p = fb.base + (u64)(y + j) * fb.stridePx + x;
		const u8 *s = rgb + (u64)j * w * 3;
		for (u32 i = 0; i < w; i++, s += 3)
			p[i] = pack(s[0], s[1], s[2]);
	}
}

void fbPlot(u32 x, u32 y, u32 color)
{
	if (fb.ready && x < fb.width && y < fb.height)
		fb.base[(u64)y * fb.stridePx + x] = color;
}

void fbBlit(u32 x, u32 y, u32 w, u32 h, const u32 *px)
{
	if (!fb.ready || x + w > fb.width || y + h > fb.height)
		return;

	for (u32 j = 0; j < h; j++) {
		volatile u32 *p = fb.base + (u64)(y + j) * fb.stridePx + x;
		const u32 *s = px + (u64)j * w;
		u32 i = 0;
		if (((uintptrT)p & 7) && i < w) {
			p[0] = s[0];
			i = 1;
		}
		volatile u64 *p64 = (volatile u64 *)(p + i);
		for (; i + 1 < w; i += 2)
			*p64++ = (u64)s[i] | (u64)s[i + 1] << 32;
		if (i < w)
			p[i] = s[i];
	}
}

void fbRead(u32 x, u32 y, u32 w, u32 h, u32 *px)
{
	if (!fb.ready || x + w > fb.width || y + h > fb.height)
		return;

	for (u32 j = 0; j < h; j++) {
		const volatile u32 *p =
			fb.base + (u64)(y + j) * fb.stridePx + x;
		u32 *d = px + (u64)j * w;
		for (u32 i = 0; i < w; i++)
			d[i] = p[i];
	}
}
