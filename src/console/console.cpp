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

constexpr u32 maxCols = 256;
constexpr u32 maxRows = 128;

static struct {
	const struct face *face;
	u32 cols, rows;
	u32 cx, cy;
	struct ink ink;
	bool colorsSet;
	bool ready;
	char cells[maxRows][maxCols];
} con;

bool consoleReady(void)
{
	return con.ready;
}

void consoleSetColors(u32 fgRgb, u32 bgRgb)
{
	inkInit(&con.ink, fgRgb, bgRgb);
	con.colorsSet = true;
}

bool consoleInit(void)
{
	if (!fbReady())
		return false;

	con.face = &faceMono;
	if (!con.face->cellWidth || !con.face->lineHeight)
		return false;
	con.cols = fbWidth() / con.face->cellWidth;
	con.rows = fbHeight() / con.face->lineHeight;
	if (con.cols > maxCols)
		con.cols = maxCols;
	if (con.rows > maxRows)
		con.rows = maxRows;
	if (!con.colorsSet)
		consoleSetColors(0xffffff, 0x000000);
	con.ready = con.cols && con.rows;
	return con.ready;
}

static void drawCell(u32 col, u32 row)
{
	textCell(con.face, col * con.face->cellWidth,
		  row * con.face->lineHeight, con.cells[row][col], &con.ink);
}

void consoleClear(void)
{
	if (!con.ready)
		return;
	fbFill(0, 0, fbWidth(), fbHeight(), con.ink.bg);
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
				drawCell(c, r);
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

void consolePutc(char c)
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
			consolePutc(' ');
		while (con.cx % 8);
		return;
	}

	con.cells[con.cy][con.cx] = c;
	drawCell(con.cx, con.cy);
	if (++con.cx >= con.cols)
		newline();
}

void consoleWrite(const char *s)
{
	while (*s)
		consolePutc(*s++);
}
