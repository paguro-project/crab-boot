// SPDX-License-Identifier: GPL-2.0
/*
 * Boot menu screen, laid out like a startup picker: one tile per entry,
 * a large icon (Linux or macOS) with the name and where it was found
 * below it, the selected tile on a rounded highlight, and a Continue
 * button.
 *
 *                     [ logo ]
 *                    crab-boot
 *                     version
 *
 *        .--------.
 *        | (icon) |    (icon)      (icon)
 *        | Debian |    Fedora      macOS
 *        | ext SSD|    ext SSD     Startup Options
 *        '--------'
 *                   ( Continue )
 *                notice, two lines
 *
 *   footer: key hints
 *
 * Sizes are in pixels for the 2560x1600 panel, like the boot screen
 * (ui.cpp). The panel is uncached Device memory: only the tiles that
 * change are redrawn, one row of pixels per 64-bit blit, and every
 * drawing path guards the pointer overlay (pointer.h). Icons keep their
 * alpha (tools/png2c.py --rle) and are blended over the tile color.
 */

#include "menu.h"
#include "fb.h"
#include "input.h"
#include "keymap.h"
#include "pointer.h"
#include "printf.h"
#include "string.h"
#include "sysreg.h"
#include "text.h"

extern const u32 logoWidth, logoHeight, logoBg;
extern const u8 logoRgb[];
extern const u32 iconLinuxWidth, iconLinuxHeight, iconLinuxRleSize;
extern const u8 iconLinuxRle[];
extern const u32 iconMacosWidth, iconMacosHeight, iconMacosRleSize;
extern const u8 iconMacosRle[];

constexpr u32 colorTitle = 0xffffff;
constexpr u32 colorDim = 0x8a96a8;
constexpr u32 colorSel = 0x1f2b40;    /* the boot screen's bar track */
constexpr u32 colorSelEdge = 0x3e5476;
constexpr u32 colorButton = 0x2c3d5a;
constexpr u32 colorAccent = 0xf5b731; /* the yellow of the crab's legs */

constexpr u32 gap = 32;
constexpr u32 tileW = 360;
constexpr u32 tileGap = 48;
constexpr u32 tilePadTop = 32;
constexpr u32 tilePadBottom = 24;
constexpr u32 tileRadius = 28;
constexpr u32 tileEdge = 3;
constexpr u32 labelGap = 16;   /* icon to name */
constexpr u32 labelInset = 16; /* text kept off the tile edges */
constexpr u32 buttonW = 280;
constexpr u32 buttonH = 64;
constexpr u32 sideMargin = 160;
constexpr u32 maxRowPx = 1024; /* widest row composed in rowBuf */

struct icon {
	const u32 *w, *h, *size;
	const u8 *rle;
};
static const struct icon iconLinux = { &iconLinuxWidth, &iconLinuxHeight,
				       &iconLinuxRleSize, iconLinuxRle };
static const struct icon iconMacos = { &iconMacosWidth, &iconMacosHeight,
				       &iconMacosRleSize, iconMacosRle };

static struct {
	const struct menuHooks *hooks;
	const char *version;
	struct bootScan scan;
	u32 sel;
	u32 bg;
	struct ink title, dim, accent;  /* over the background */
	struct ink titleSel, dimSel;    /* over the selection */
	struct ink titleButton;         /* over the button */
	u32 shown;                      /* tiles laid out */
	u32 perRow;
	u32 tileH, iconBox;
	u32 tileX[bootMaxEntries], tileY[bootMaxEntries];
	u32 buttonX, buttonY;
	u32 noticeY, footerY;
	char notice[2][192];
	bool noticeWarn; /* first notice line in the accent color */
	u32 rowBuf[maxRowPx];
} m;

static u32 centerX(u32 w)
{
	return w < fbWidth() ? (fbWidth() - w) / 2 : 0;
}

/* fg over bg (0xRRGGBB), alpha 0..255. */
static u32 mix(u32 fg, u32 bg, u32 a)
{
	u32 out = 0;
	for (u32 s = 0; s <= 16; s += 8) {
		u32 f = (fg >> s) & 0xff, b = (bg >> s) & 0xff;
		out |= ((f * a + b * (255 - a) + 127) / 255) << s;
	}
	return out;
}

/*
 * Coverage (0..255) of pixel (i, j) of a w x h rectangle with corners of
 * radius r: 4x4 samples per pixel against the corner circle, in 1/8 px.
 */
static u32 cornerCoverage(u32 i, u32 j, u32 w, u32 h, u32 r)
{
	/* Nearest point of the inner rectangle the corners are drawn
	 * around; pixels outside the four corner squares are inside. */
	u32 ci = i < r ? r : i >= w - r ? w - r : i;
	u32 cj = j < r ? r : j >= h - r ? h - r : j;
	if (ci == i || cj == j)
		return 255;
	s32 cx = (s32)ci * 8, cy = (s32)cj * 8, rr = (s32)r * 8;
	u32 in = 0;
	for (s32 sy = 0; sy < 4; sy++)
		for (s32 sx = 0; sx < 4; sx++) {
			s32 dx = (s32)i * 8 + 2 * sx + 1 - cx;
			s32 dy = (s32)j * 8 + 2 * sy + 1 - cy;
			if (dx * dx + dy * dy <= rr * rr)
				in++;
		}
	return in * 255 / 16;
}

/*
 * Anti-aliased rounded rectangle over a solid bg: a fill, and an edge
 * `e` pixels wide drawn as the ring between the outer shape and the
 * inner one (radius r - e), both resolved per pixel so the corners of
 * the inner shape never paint outside the outer one. e = 0: no edge.
 */
static void roundRect(u32 x, u32 y, u32 w, u32 h, u32 r, u32 e, u32 fill,
		      u32 edge, u32 bg)
{
	if (w > maxRowPx || w <= 2 * e || h <= 2 * e)
		return;
	if (2 * r > w)
		r = w / 2;
	if (2 * r > h)
		r = h / 2;
	u32 ri = r > e ? r - e : 0;
	u32 fillPx = fbColor(fill), edgePx = fbColor(edge);
	pointerGuard(x, y, w, h);
	for (u32 j = 0; j < h; j++) {
		/* Rows between the corners: edge, fill, edge, no blending. */
		if (j >= r && j < h - r) {
			for (u32 i = 0; i < w; i++)
				m.rowBuf[i] = i < e || i >= w - e ? edgePx
								  : fillPx;
			fbBlit(x, y + j, w, 1, m.rowBuf);
			continue;
		}
		for (u32 i = 0; i < w; i++) {
			u32 ao = cornerCoverage(i, j, w, h, r);
			u32 ai = i >= e && i < w - e && j >= e && j < h - e
				? cornerCoverage(i - e, j - e, w - 2 * e,
						 h - 2 * e, ri)
				: 0;
			u32 under = ao == 255 ? edge : mix(edge, bg, ao);
			m.rowBuf[i] = fbColor(ai == 255 ? fill
						      : mix(fill, under, ai));
		}
		fbBlit(x, y + j, w, 1, m.rowBuf);
	}
}

/* Icon centered in a box x..x+box, top at y, blended over bg. */
static void drawIcon(const struct icon &ic, u32 x, u32 y, u32 box, u32 bg)
{
	u32 w = *ic.w, h = *ic.h;
	if (w > maxRowPx || w > box)
		return;
	x += (box - w) / 2;
	pointerGuard(x, y, w, h);
	const u8 *p = ic.rle, *end = ic.rle + *ic.size;
	for (u32 j = 0; j < h; j++) {
		u32 i = 0;
		while (i < w && p + 6 <= end) {
			u32 n = p[0] | (p[1] << 8);
			u32 rgb = ((u32)p[2] << 16) | ((u32)p[3] << 8) | p[4];
			u32 px = fbColor(p[5] == 255 ? rgb : mix(rgb, bg, p[5]));
			for (u32 k = 0; k < n && i < w; k++)
				m.rowBuf[i++] = px;
			p += 6;
		}
		fbBlit(x, y + j, w, 1, m.rowBuf);
	}
}

/* Copies `s` into `buf`, cut with "..." so it fits in maxW pixels. */
static const char *fit(const struct face *f, const char *s, u32 maxW,
		       char *buf, u32 size)
{
	snprintf(buf, size, "%s", s);
	u32 n = (u32)strlen(buf);
	while (n > 3 && textWidth(f, buf) > maxW) {
		n--;
		buf[n - 3] = '.';
		buf[n - 2] = '.';
		buf[n - 1] = '.';
		buf[n] = '\0';
	}
	return buf;
}

/* Text centered in x..x+w; the area must hold the ink's background. */
static void centeredText(const struct face *f, u32 x, u32 w, u32 y,
			 const char *s, const struct ink *ink)
{
	char buf[160];
	const char *t = fit(f, s, w, buf, sizeof(buf));
	u32 tw = textWidth(f, t);
	u32 tx = x + (w > tw ? (w - tw) / 2 : 0);
	pointerGuard(tx, y, tw, f->lineHeight);
	textDraw(f, tx, y, t, ink);
}

static const struct icon &iconFor(EntryKind k)
{
	return k == EntryKind::macos ? iconMacos : iconLinux;
}

static void drawTile(u32 i)
{
	if (i >= m.shown)
		return;
	const struct bootEntry &e = m.scan.entries[i];
	bool sel = i == m.sel;
	u32 x = m.tileX[i], y = m.tileY[i];
	const struct face *f = &faceText;
	u32 under = sel ? colorSel : logoBg;

	if (sel) {
		roundRect(x, y, tileW, m.tileH, tileRadius, tileEdge, colorSel,
			  colorSelEdge, logoBg);
	} else {
		pointerGuard(x, y, tileW, m.tileH);
		fbFill(x, y, tileW, m.tileH, m.bg);
	}

	u32 iy = y + tilePadTop;
	drawIcon(iconFor(e.kind), x, iy, tileW, under);
	u32 ty = iy + m.iconBox + labelGap;
	u32 tx = x + labelInset, tw = tileW - 2 * labelInset;
	centeredText(f, tx, tw, ty, e.title, sel ? &m.titleSel : &m.title);
	centeredText(f, tx, tw, ty + f->lineHeight, e.detail,
		     sel ? &m.dimSel : &m.dim);
	pointerRestore();
}

static void drawButton(void)
{
	roundRect(m.buttonX, m.buttonY, buttonW, buttonH, buttonH / 2, 0,
		  colorButton, colorButton, logoBg);
	const struct face *f = &faceText;
	centeredText(f, m.buttonX, buttonW,
		     m.buttonY + (buttonH - f->lineHeight) / 2, "Continue",
		     &m.titleButton);
	pointerRestore();
}

static void centeredLine(u32 y, const char *s, const struct ink *ink)
{
	const struct face *f = &faceText;
	pointerGuard(0, y, fbWidth(), f->lineHeight);
	fbFill(0, y, fbWidth(), f->lineHeight, m.bg);
	if (s[0])
		centeredText(f, gap, fbWidth() - 2 * gap, y, s, ink);
	pointerRestore();
}

static void drawNotice(void)
{
	centeredLine(m.noticeY, m.notice[0], m.noticeWarn ? &m.accent : &m.dim);
	centeredLine(m.noticeY + faceText.lineHeight, m.notice[1], &m.dim);
}

static void setNotice(bool warn, const char *l1, const char *l2)
{
	snprintf(m.notice[0], sizeof(m.notice[0]), "%s", l1);
	snprintf(m.notice[1], sizeof(m.notice[1]), "%s", l2);
	m.noticeWarn = warn;
	drawNotice();
}

/* The notice that goes with a fresh scan. */
static void scanNotice(void)
{
	if (m.scan.notice[0])
		setNotice(m.scan.warn, m.scan.notice, m.scan.hint);
	else
		setNotice(false, "", "");
}

/*
 * Lays the tiles out in centered rows and draws the whole screen. The
 * logo is dropped when it would push the tiles off the panel.
 */
static void layout(void)
{
	const struct face *f = &faceText;
	u32 iconH = *iconLinux.h > *iconMacos.h ? *iconLinux.h : *iconMacos.h;
	m.iconBox = iconH;
	m.tileH = tilePadTop + iconH + labelGap + 2 * f->lineHeight +
		  tilePadBottom;

	u32 avail = fbWidth() > 2 * sideMargin ? fbWidth() - 2 * sideMargin : 0;
	m.perRow = (avail + tileGap) / (tileW + tileGap);
	if (!m.perRow)
		m.perRow = 1;
	m.shown = m.scan.count;
	u32 rows = (m.shown + m.perRow - 1) / m.perRow;

	u32 head = faceTitle.lineHeight + f->lineHeight + 2 * gap;
	u32 tail = gap + buttonH + gap + 2 * f->lineHeight;
	u32 footer = f->lineHeight + 2 * gap;
	u32 logo = logoHeight + gap;
	u32 room = fbHeight() > head + tail + footer
		? fbHeight() - head - tail - footer : 0;
	/* Rows that fit without the logo; the rest is not shown. */
	u32 rowStep = m.tileH + tileGap;
	u32 maxRows = (room + tileGap) / rowStep;
	if (rows > maxRows) {
		rows = maxRows;
		m.shown = rows * m.perRow;
	}
	u32 grid = rows ? rows * rowStep - tileGap : 0;
	if (logo + head + grid + tail + footer > fbHeight())
		logo = 0;
	if (m.sel >= m.shown)
		m.sel = 0;

	u32 block = logo + head + grid + tail;
	u32 area = fbHeight() - footer;
	u32 y = block < area ? (area - block) / 2 : 0;

	pointerGuard(0, 0, fbWidth(), fbHeight());
	fbFill(0, 0, fbWidth(), fbHeight(), m.bg);
	if (logo) {
		fbBlitRgb(centerX(logoWidth), y, logoWidth, logoHeight, logoRgb);
		y += logo;
	}
	textDraw(&faceTitle, centerX(textWidth(&faceTitle, "crab-boot")), y,
		 "crab-boot", &m.title);
	y += faceTitle.lineHeight;
	textDraw(f, centerX(textWidth(f, m.version)), y, m.version, &m.dim);
	y += f->lineHeight + 2 * gap;

	for (u32 i = 0; i < m.shown; i++) {
		u32 row = i / m.perRow, col = i % m.perRow;
		u32 inRow = m.shown - row * m.perRow;
		if (inRow > m.perRow)
			inRow = m.perRow;
		u32 rowW = inRow * (tileW + tileGap) - tileGap;
		m.tileX[i] = centerX(rowW) + col * (tileW + tileGap);
		m.tileY[i] = y + row * rowStep;
	}
	y += grid + gap;
	m.buttonX = centerX(buttonW);
	m.buttonY = y;
	y += buttonH + gap;
	m.noticeY = y;
	m.footerY = fbHeight() - f->lineHeight - gap;

	for (u32 i = 0; i < m.shown; i++)
		drawTile(i);
	drawButton();
	scanNotice();
	centeredLine(m.footerY,
		     "Arrows: choose    Enter or Continue: select    "
		     "Click: choose, click again to select    R: scan again",
		     &m.dim);
	pointerRestore();
}

static void select(u32 i)
{
	if (i >= m.shown || i == m.sel)
		return;
	u32 old = m.sel;
	m.sel = i;
	drawTile(old);
	drawTile(i);
}

/* Enter, Continue or a second click: start the kernel, or explain how
 * macOS starts. */
static void activate(u32 i)
{
	if (i >= m.shown)
		return;
	const struct bootEntry &e = m.scan.entries[i];
	char l1[160];
	if (e.kind == EntryKind::macos && e.ref != macosPicker &&
	    m.hooks->bootMacos) {
		snprintf(l1, sizeof(l1), "Starting %s...", e.title);
		setNotice(false, l1, "Restarting into macOS.");
		m.hooks->bootMacos(e.ref);
		return;
	}
	if (e.kind == EntryKind::macos) {
		setNotice(true,
			  "macOS starts from Apple's startup picker:",
			  "shut down, then press and hold the power button "
			  "until Startup Options appear.");
		return;
	}
	snprintf(l1, sizeof(l1), "Starting %s...", e.title);
	setNotice(false, l1, "");
	if (m.hooks->boot)
		m.hooks->boot(e.ref);
}

static void rescan(void)
{
	setNotice(false, "Scanning...", "");
	m.hooks->scan(m.scan);
	m.sel = 0;
	layout();
}

/* Tile under the pointer's hotspot, or -1. */
static s32 tileAt(u32 x, u32 y)
{
	for (u32 i = 0; i < m.shown; i++)
		if (x >= m.tileX[i] && x < m.tileX[i] + tileW &&
		    y >= m.tileY[i] && y < m.tileY[i] + m.tileH)
			return (s32)i;
	return -1;
}

static bool onButton(u32 x, u32 y)
{
	return x >= m.buttonX && x < m.buttonX + buttonW && y >= m.buttonY &&
	       y < m.buttonY + buttonH;
}

static void click(void)
{
	u32 px, py;
	if (!pointerPos(&px, &py))
		return;
	if (onButton(px, py)) {
		activate(m.sel);
		return;
	}
	s32 t = tileAt(px, py);
	if (t < 0)
		return;
	if ((u32)t == m.sel)
		activate(m.sel);
	else
		select((u32)t);
}

static void handle(const struct inputEvent &e)
{
	s32 dx, dy;
	if (inputPointerDelta(e, &dx, &dy)) {
		pointerMove(dx, dy);
		return;
	}
	if (e.type == InputType::button) {
		if (e.code == 1 && e.state)
			click();
		return;
	}
	if (e.type != InputType::key || !e.state)
		return;
	switch (e.code) {
	case keymapLeft:
		if (m.sel)
			select(m.sel - 1);
		break;
	case keymapRight:
		select(m.sel + 1);
		break;
	case keymapUp:
		if (m.sel >= m.perRow)
			select(m.sel - m.perRow);
		break;
	case keymapDown:
		select(m.sel + m.perRow < m.shown ? m.sel + m.perRow
						  : m.shown - 1);
		break;
	case keymapEnter:
		activate(m.sel);
		break;
	case 'r':
	case 'R':
		rescan();
		break;
	case keymapEsc:
		scanNotice();
		break;
	default:
		break;
	}
}

void menuRun(const char *version, const struct menuHooks &hooks,
	     bool pointer, const struct bootScan *first)
{
	m.hooks = &hooks;
	m.version = version;
	m.bg = fbColor(logoBg);
	inkInit(&m.title, colorTitle, logoBg);
	inkInit(&m.dim, colorDim, logoBg);
	inkInit(&m.accent, colorAccent, logoBg);
	inkInit(&m.titleSel, colorTitle, colorSel);
	inkInit(&m.dimSel, colorDim, colorSel);
	inkInit(&m.titleButton, colorTitle, colorButton);

	if (first)
		m.scan = *first;
	else
		hooks.scan(m.scan);
	m.sel = 0;
	layout();
	menuSetNoticeSink(setNotice);
	pointerShow(pointer);

	u64 freq = readSysreg(Sysreg::cntfrqEl0);
	for (;;) {
		hooks.pump();
		struct inputEvent e;
		while (InputQueue::pop(e))
			handle(e);
		u64 until = readSysreg(Sysreg::cntpctEl0) + freq / 100;
		while (readSysreg(Sysreg::cntpctEl0) < until)
			;
	}
}
