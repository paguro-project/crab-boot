// SPDX-License-Identifier: GPL-2.0
/*
 * Full-screen text console on top of fb.c, in the monospaced face
 * (Fira Code, see text.h).
 *
 * The screen contents are mirrored in a character buffer. Scrolling shifts
 * that buffer and redraws only the cells whose character changed: with the
 * MMU off the framebuffer is Device memory, and reading it back to move
 * pixels would be far slower than drawing glyphs again.
 */

#include "console.h"
#include "fb.h"
#include "text.h"

#define MAX_COLS 256
#define MAX_ROWS 128

static struct {
	const struct face *face;
	u32 cols, rows;
	u32 cx, cy;
	struct ink ink;
	bool colors_set;
	bool ready;
	char cells[MAX_ROWS][MAX_COLS];
} con;

bool console_ready(void)
{
	return con.ready;
}

void console_set_colors(u32 fg_rgb, u32 bg_rgb)
{
	ink_init(&con.ink, fg_rgb, bg_rgb);
	con.colors_set = true;
}

bool console_init(void)
{
	if (!fb_ready())
		return false;

	con.face = &face_mono;
	if (!con.face->cell_width || !con.face->line_height)
		return false;
	con.cols = fb_width() / con.face->cell_width;
	con.rows = fb_height() / con.face->line_height;
	if (con.cols > MAX_COLS)
		con.cols = MAX_COLS;
	if (con.rows > MAX_ROWS)
		con.rows = MAX_ROWS;
	if (!con.colors_set)
		console_set_colors(0xffffff, 0x000000);
	con.ready = con.cols && con.rows;
	return con.ready;
}

static void draw_cell(u32 col, u32 row)
{
	text_cell(con.face, col * con.face->cell_width,
		  row * con.face->line_height, con.cells[row][col], &con.ink);
}

void console_clear(void)
{
	if (!con.ready)
		return;
	fb_fill(0, 0, fb_width(), fb_height(), con.ink.bg);
	for (u32 r = 0; r < con.rows; r++)
		for (u32 c = 0; c < con.cols; c++)
			con.cells[r][c] = ' ';
	con.cx = 0;
	con.cy = 0;
}

static void scroll(void)
{
	for (u32 r = 0; r < con.rows; r++) {
		for (u32 c = 0; c < con.cols; c++) {
			char next = r + 1 < con.rows ? con.cells[r + 1][c] : ' ';
			if (con.cells[r][c] != next) {
				con.cells[r][c] = next;
				draw_cell(c, r);
			}
		}
	}
}

static void newline(void)
{
	con.cx = 0;
	if (con.cy + 1 < con.rows)
		con.cy++;
	else
		scroll();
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

	con.cells[con.cy][con.cx] = c;
	draw_cell(con.cx, con.cy);
	if (++con.cx >= con.cols)
		newline();
}

void console_write(const char *s)
{
	while (*s)
		console_putc(*s++);
}
