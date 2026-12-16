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

void ink_init(struct ink *ink, u32 fg_rgb, u32 bg_rgb)
{
	u32 fr = (fg_rgb >> 16) & 0xff, fg = (fg_rgb >> 8) & 0xff, fbl = fg_rgb & 0xff;
	u32 br = (bg_rgb >> 16) & 0xff, bg = (bg_rgb >> 8) & 0xff, bb = bg_rgb & 0xff;

	for (u32 a = 0; a < 256; a++) {
		u32 r = (fr * a + br * (255 - a) + 127) / 255;
		u32 g = (fg * a + bg * (255 - a) + 127) / 255;
		u32 b = (fbl * a + bb * (255 - a) + 127) / 255;
		ink->level[a] = fb_color(r << 16 | g << 8 | b);
	}
	ink->bg = ink->level[0];
}

static const struct glyph *lookup(const struct face *f, char c)
{
	u32 i = (u8)c;

	if (i < f->first || i >= f->first + f->count)
		i = '?';
	if (i < f->first || i >= f->first + f->count)
		return NULL;
	return &f->glyphs[i - f->first];
}

/* Draws one glyph with its origin (pen, baseline), clipped to a box. */
static void draw_glyph(const struct face *f, const struct glyph *g, s32 pen,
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
				fb_plot((u32)x, (u32)y, ink->level[a]);
		}
	}
}

u32 text_width(const struct face *f, const char *s)
{
	u32 pen = 0;

	for (; *s; s++) {
		const struct glyph *g = lookup(f, *s);
		if (g)
			pen += g->advance;
	}
	return (pen + 32) / 64;
}

u32 text_draw(const struct face *f, u32 x, u32 y, const char *s,
	      const struct ink *ink)
{
	u32 pen = x * 64;
	s32 baseline = (s32)(y + f->ascent);

	for (; *s; s++) {
		const struct glyph *g = lookup(f, *s);
		if (!g)
			continue;
		if (g->w)
			draw_glyph(f, g, (s32)((pen + 32) / 64), baseline, ink, 0,
				   0, (s32)fb_width(), (s32)fb_height());
		pen += g->advance;
	}
	return (pen + 32) / 64 - x;
}

void text_cell(const struct face *f, u32 x, u32 y, char c,
	       const struct ink *ink)
{
	u32 w = f->cell_width, h = f->line_height;
	const struct glyph *g = lookup(f, c);

	fb_fill(x, y, w, h, ink->bg);
	if (g && g->w)
		draw_glyph(f, g, (s32)x, (s32)(y + f->ascent), ink, (s32)x,
			   (s32)y, (s32)(x + w), (s32)(y + h));
}
