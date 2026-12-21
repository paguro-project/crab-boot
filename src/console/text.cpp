// SPDX-License-Identifier: GPL-2.0
/*
 * Anti-aliased text rendering from build-time glyph atlases.
 *
 * Blending happens against a solid background color known in advance, so
 * the framebuffer is never read back (slow with the MMU off). The 256
 * possible coverage values are turned into native pixels once per color
 * pair (struct ink).
 */

#include "text.h"
#include "fb.h"

void inkInit(struct ink *ink, u32 fgRgb, u32 bgRgb)
{
	u32 fr = (fgRgb >> 16) & 0xff, fg = (fgRgb >> 8) & 0xff, fbl = fgRgb & 0xff;
	u32 br = (bgRgb >> 16) & 0xff, bg = (bgRgb >> 8) & 0xff, bb = bgRgb & 0xff;

	for (u32 a = 0; a < 256; a++) {
		u32 r = (fr * a + br * (255 - a) + 127) / 255;
		u32 g = (fg * a + bg * (255 - a) + 127) / 255;
		u32 b = (fbl * a + bb * (255 - a) + 127) / 255;
		ink->level[a] = fbColor(r << 16 | g << 8 | b);
	}
	ink->bg = ink->level[0];
}

static const struct glyph *lookup(const struct face *f, char c)
{
	u32 i = (u8)c;

	if (i < f->first || i >= f->first + f->count)
		i = '?';
	if (i < f->first || i >= f->first + f->count)
		return nullptr;
	return &f->glyphs[i - f->first];
}

/* Draws one glyph with its origin (pen, baseline), clipped to a box. */
static void drawGlyph(const struct face *f, const struct glyph *g, s32 pen,
		       s32 baseline, const struct ink *ink, s32 cx0, s32 cy0,
		       s32 cx1, s32 cy1)
{
	const u8 *bits = f->bits + g->offset;
	s32 x0 = pen + g->left;
	s32 y0 = baseline - g->top;

	for (s32 j = 0; j < g->h; j++) {
		s32 y = y0 + j;
		if (y < cy0 || y >= cy1)
			continue;
		for (s32 i = 0; i < g->w; i++) {
			s32 x = x0 + i;
			u8 a = bits[j * g->w + i];
			if (a && x >= cx0 && x < cx1)
				fbPlot((u32)x, (u32)y, ink->level[a]);
		}
	}
}

u32 textWidth(const struct face *f, const char *s)
{
	u32 pen = 0;

	for (; *s; s++) {
		const struct glyph *g = lookup(f, *s);
		if (g)
			pen += g->advance;
	}
	return (pen + 32) / 64;
}

u32 textDraw(const struct face *f, u32 x, u32 y, const char *s,
	      const struct ink *ink)
{
	u32 pen = x * 64;
	s32 baseline = (s32)(y + f->ascent);

	for (; *s; s++) {
		const struct glyph *g = lookup(f, *s);
		if (!g)
			continue;
		if (g->w)
			drawGlyph(f, g, (s32)((pen + 32) / 64), baseline, ink, 0,
				   0, (s32)fbWidth(), (s32)fbHeight());
		pen += g->advance;
	}
	return (pen + 32) / 64 - x;
}

/* Largest console cell composed off-screen (the 26 px face is 16 x 35). */
constexpr u32 cellMaxW = 32;
constexpr u32 cellMaxH = 64;
static u32 gCell[cellMaxW * cellMaxH];

void textCell(const struct face *f, u32 x, u32 y, char c,
	       const struct ink *ink)
{
	u32 w = f->cellWidth, h = f->lineHeight;
	const struct glyph *g = lookup(f, c);

	if (w > cellMaxW || h > cellMaxH) {
		/* Too big to compose: background, then glyph on top. */
		fbFill(x, y, w, h, ink->bg);
		if (g && g->w)
			drawGlyph(f, g, (s32)x, (s32)(y + f->ascent), ink,
				   (s32)x, (s32)y, (s32)(x + w), (s32)(y + h));
		return;
	}

	/* Compose the cell in RAM so each panel pixel is written once. */
	for (u32 i = 0; i < w * h; i++)
		gCell[i] = ink->bg;
	if (g && g->w) {
		const u8 *bits = f->bits + g->offset;
		s32 x0 = g->left;
		s32 y0 = (s32)f->ascent - g->top;
		for (s32 j = 0; j < g->h; j++) {
			s32 cy = y0 + j;
			if (cy < 0 || cy >= (s32)h)
				continue;
			for (s32 i = 0; i < g->w; i++) {
				s32 cx = x0 + i;
				u8 a = bits[j * g->w + i];
				if (a && cx >= 0 && cx < (s32)w)
					gCell[(u32)cy * w + (u32)cx] =
						ink->level[a];
			}
		}
	}
	fbBlit(x, y, w, h, gCell);
}
