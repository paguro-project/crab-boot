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

extern const u32 logoWidth, logoHeight, logoBg;
extern const u8 logoRgb[];

constexpr u32 colorTitle = 0xffffff;
constexpr u32 colorDim = 0x8a96a8;
constexpr u32 colorTrack = 0x1f2b40;
constexpr u32 colorBar = 0xf5b731;	/* the yellow of the crab's legs */
constexpr u32 colorFail = 0xff5a5a;

constexpr u32 gap = 32;

static struct {
	bool ready;
	u32 bgRgb, bg;
	struct ink title, dim, fail;
	u32 barX, barY, barW, barH;
	u32 statusY;
	u32 footerY;
} ui;

static u32 centerX(u32 w)
{
	return w < fbWidth() ? (fbWidth() - w) / 2 : 0;
}

static void centeredLine(u32 y, const struct face *f, const char *s,
			  const struct ink *ink)
{
	/* Clear the whole width: the previous text may have been longer. */
	fbFill(0, y, fbWidth(), f->lineHeight, ui.bg);
	textDraw(f, centerX(textWidth(f, s)), y, s, ink);
}

void uiInit(const char *version)
{
	u32 logo = logoHeight <= fbHeight() / 2 ? logoHeight : 0;

	ui.bgRgb = logoBg;
	ui.bg = fbColor(logoBg);
	inkInit(&ui.title, colorTitle, logoBg);
	inkInit(&ui.dim, colorDim, logoBg);
	inkInit(&ui.fail, colorFail, logoBg);
	ui.barW = 480;
	ui.barH = 8;

	/* Total height of the block, to center it vertically. */
	u32 block = logo + gap + faceTitle.lineHeight +
		    faceText.lineHeight + 2 * gap + ui.barH + gap +
		    faceText.lineHeight;
	u32 y = block < fbHeight() ? (fbHeight() - block) / 2 : 0;

	fbFill(0, 0, fbWidth(), fbHeight(), ui.bg);

	if (logo) {
		fbBlitRgb(centerX(logoWidth), y, logoWidth, logoHeight,
			    logoRgb);
		y += logo + gap;
	}

	centeredLine(y, &faceTitle, "crab-boot", &ui.title);
	y += faceTitle.lineHeight;
	centeredLine(y, &faceText, version, &ui.dim);
	y += faceText.lineHeight + 2 * gap;

	ui.barX = centerX(ui.barW);
	ui.barY = y;
	fbFill(ui.barX, ui.barY, ui.barW, ui.barH, fbColor(colorTrack));
	y += ui.barH + gap;

	ui.statusY = y;
	ui.footerY = fbHeight() - faceText.lineHeight - gap;
	ui.ready = true;
}

static void drawBar(u32 percent, u32 color)
{
	u32 filled = ui.barW * (percent > 100 ? 100 : percent) / 100;

	fbFill(ui.barX, ui.barY, filled, ui.barH, fbColor(color));
	fbFill(ui.barX + filled, ui.barY, ui.barW - filled, ui.barH,
		fbColor(colorTrack));
}

void uiStatus(u32 percent, const char *fmt, ...)
{
	char buf[128];
	vaList ap;

	if (!ui.ready)
		return;
	__builtin_va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	__builtin_va_end(ap);

	drawBar(percent, colorBar);
	centeredLine(ui.statusY, &faceText, buf, &ui.dim);
}

void uiFail(const char *fmt, ...)
{
	char buf[128];
	vaList ap;

	if (!ui.ready)
		return;
	__builtin_va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	__builtin_va_end(ap);

	drawBar(100, colorFail);
	centeredLine(ui.statusY, &faceText, buf, &ui.fail);
}

void uiFooter(const char *fmt, ...)
{
	char buf[160];
	vaList ap;

	if (!ui.ready)
		return;
	__builtin_va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	__builtin_va_end(ap);

	centeredLine(ui.footerY, &faceText, buf, &ui.dim);
}
