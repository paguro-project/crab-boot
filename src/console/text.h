/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CRAB_TEXT_H
#define CRAB_TEXT_H

#include "types.h"

/*
 * Anti-aliased text from glyph atlases generated at build time by
 * tools/fontgen.swift (8-bit coverage per pixel, metrics in pixels).
 */

struct glyph {
	u16 w, h;      /* bitmap size, 0 for blank glyphs */
	s16 left;      /* from the pen position to the first column */
	s16 top;       /* from the baseline up to the first row */
	u32 advance;   /* in 1/64 pixel */
	u32 offset;    /* into face.bits, w * h bytes row by row */
};

struct face {
	u16 ascent, descent, line_height;
	u16 cell_width; /* advance of "M", rounded: the cell of monospaced faces */
	u16 first, count;
	const struct glyph *glyphs;
	const u8 *bits;
};

/* Generated faces (see CMakeLists.txt). */
extern const struct face face_title;   /* Fira Sans Medium, boot screen title */
extern const struct face face_text;    /* Fira Sans Regular, boot screen text */
extern const struct face face_mono;    /* Fira Code Regular, console */

/* Foreground colors blended over a known background, per coverage level. */
struct ink {
	u32 bg;
	u32 level[256];
};

void ink_init(struct ink *ink, u32 fg_rgb, u32 bg_rgb);

/*
 * Draws `s` with the top of its line box at y. Pixels of the glyph boxes
 * that have no coverage are not written: the area must already hold the
 * background color. Returns the width in pixels.
 */
u32 text_draw(const struct face *f, u32 x, u32 y, const char *s,
	      const struct ink *ink);
u32 text_width(const struct face *f, const char *s);

/*
 * Monospaced cell for the console: fills the cell with the background and
 * draws `c` clipped to it.
 */
void text_cell(const struct face *f, u32 x, u32 y, char c,
	       const struct ink *ink);

#endif
