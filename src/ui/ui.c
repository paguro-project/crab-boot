// SPDX-License-Identifier: GPL-2.0
/*
 * Boot screen.
 *
 *              [ logo ]
 *             crab-boot
 *              version
 *          [=====-------]
 *            status line
 *
 *   footer
 *
 * Sizes are in pixels for the 2560x1600 panel of the MacBook Air M1. The
 * logo comes from assets/ through tools/png2c.py, already blended over the
 * background color; the text uses the Fira Sans atlases (see text.h).
 */

#include "ui.h"
#include "fb.h"
#include "printf.h"
#include "text.h"

extern const u32 logo_width, logo_height, logo_bg;
extern const u8 logo_rgb[];

#define COLOR_TITLE   0xffffff
#define COLOR_DIM     0x8a96a8
#define COLOR_TRACK   0x1f2b40
#define COLOR_BAR     0xf5b731 /* the yellow of the crab's legs */
#define COLOR_FAIL    0xff5a5a

#define GAP 32

static struct {
	bool ready;
	u32 bg_rgb, bg;
	struct ink title, dim, fail;
	u32 bar_x, bar_y, bar_w, bar_h;
	u32 status_y;
	u32 footer_y;
} ui;

static u32 center_x(u32 w)
{
	return w < fb_width() ? (fb_width() - w) / 2 : 0;
}

static void centered_line(u32 y, const struct face *f, const char *s,
			  const struct ink *ink)
{
	/* Clear the whole width: the previous text may have been longer. */
	fb_fill(0, y, fb_width(), f->line_height, ui.bg);
	text_draw(f, center_x(text_width(f, s)), y, s, ink);
}

void ui_init(const char *version)
{
	u32 logo = logo_height <= fb_height() / 2 ? logo_height : 0;

	ui.bg_rgb = logo_bg;
	ui.bg = fb_color(logo_bg);
	ink_init(&ui.title, COLOR_TITLE, logo_bg);
	ink_init(&ui.dim, COLOR_DIM, logo_bg);
	ink_init(&ui.fail, COLOR_FAIL, logo_bg);
	ui.bar_w = 480;
	ui.bar_h = 8;

	/* Total height of the block, to center it vertically. */
	u32 block = logo + GAP + face_title.line_height +
		    face_text.line_height + 2 * GAP + ui.bar_h + GAP +
		    face_text.line_height;
	u32 y = block < fb_height() ? (fb_height() - block) / 2 : 0;

	fb_fill(0, 0, fb_width(), fb_height(), ui.bg);

	if (logo) {
		fb_blit_rgb(center_x(logo_width), y, logo_width, logo_height,
			    logo_rgb);
		y += logo + GAP;
	}

	centered_line(y, &face_title, "crab-boot", &ui.title);
	y += face_title.line_height;
	centered_line(y, &face_text, version, &ui.dim);
	y += face_text.line_height + 2 * GAP;

	ui.bar_x = center_x(ui.bar_w);
	ui.bar_y = y;
	fb_fill(ui.bar_x, ui.bar_y, ui.bar_w, ui.bar_h, fb_color(COLOR_TRACK));
	y += ui.bar_h + GAP;

	ui.status_y = y;
	ui.footer_y = fb_height() - face_text.line_height - GAP;
	ui.ready = true;
}

static void draw_bar(u32 percent, u32 color)
{
	u32 filled = ui.bar_w * (percent > 100 ? 100 : percent) / 100;

	fb_fill(ui.bar_x, ui.bar_y, filled, ui.bar_h, fb_color(color));
	fb_fill(ui.bar_x + filled, ui.bar_y, ui.bar_w - filled, ui.bar_h,
		fb_color(COLOR_TRACK));
}

void ui_status(u32 percent, const char *fmt, ...)
{
	char buf[128];
	va_list ap;

	if (!ui.ready)
		return;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);

	draw_bar(percent, COLOR_BAR);
	centered_line(ui.status_y, &face_text, buf, &ui.dim);
}

void ui_fail(const char *fmt, ...)
{
	char buf[128];
	va_list ap;

	if (!ui.ready)
		return;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);

	draw_bar(100, COLOR_FAIL);
	centered_line(ui.status_y, &face_text, buf, &ui.fail);
}

void ui_footer(const char *fmt, ...)
{
	char buf[160];
	va_list ap;

	if (!ui.ready)
		return;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);

	centered_line(ui.footer_y, &face_text, buf, &ui.dim);
}
