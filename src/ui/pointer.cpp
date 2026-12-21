// SPDX-License-Identifier: GPL-2.0
/*
 * Pointer overlay, see pointer.h. Arrow bitmap, hotspot top-left: 'X'
 * outline, '.' fill, ' ' clear.
 */

#include "pointer.h"
#include "fb.h"

static const char *const arrow[] = {
	"X           ",
	"XX          ",
	"X.X         ",
	"X..X        ",
	"X...X       ",
	"X....X      ",
	"X.....X     ",
	"X......X    ",
	"X.......X   ",
	"X........X  ",
	"X.........X ",
	"X......XXXXX",
	"X...X..X    ",
	"X..XX..X    ",
	"X.X  X..X   ",
	"XX   X..X   ",
	"X     X..X  ",
	"      X..X  ",
	"       XX   ",
};
constexpr u32 arrowW = 12;
constexpr u32 arrowH = arraySize(arrow);
/* Doubled on panels wider than 2000 px (the 2560x1600 Retina one). */
constexpr u32 arrowMaxScale = 2;
constexpr u32 ptrMaxW = arrowW * arrowMaxScale;
constexpr u32 ptrMaxH = arrowH * arrowMaxScale;

static struct {
	bool on;      /* wanted on screen */
	bool placed;  /* hotspot set once */
	bool drawn;   /* currently on the panel */
	bool guarded; /* hidden by a drawing path, to be restored */
	u32 x, y;     /* hotspot */
	u32 w, h;     /* drawn size, clipped at the panel edges */
	u32 scale;
	u32 saveUnder[ptrMaxW * ptrMaxH];
	u32 composed[ptrMaxW * ptrMaxH];
} ptr;

static void hide(void)
{
	if (!ptr.drawn)
		return;
	fbBlit(ptr.x, ptr.y, ptr.w, ptr.h, ptr.saveUnder);
	ptr.drawn = false;
}

static void draw(void)
{
	if (ptr.drawn || !ptr.on)
		return;
	if (!ptr.scale)
		ptr.scale = fbWidth() > 2000 ? arrowMaxScale : 1;
	u32 fullW = arrowW * ptr.scale, fullH = arrowH * ptr.scale;
	ptr.w = fbWidth() - ptr.x < fullW ? fbWidth() - ptr.x : fullW;
	ptr.h = fbHeight() - ptr.y < fullH ? fbHeight() - ptr.y : fullH;

	fbRead(ptr.x, ptr.y, ptr.w, ptr.h, ptr.saveUnder);
	u32 black = fbColor(0x000000), white = fbColor(0xffffff);
	for (u32 j = 0; j < ptr.h; j++) {
		const char *row = arrow[j / ptr.scale];
		for (u32 i = 0; i < ptr.w; i++) {
			char c = row[i / ptr.scale];
			u32 k = j * ptr.w + i;
			/* macOS pointer: black fill, white outline. */
			ptr.composed[k] = c == 'X' ? white
					: c == '.' ? black
						   : ptr.saveUnder[k];
		}
	}
	fbBlit(ptr.x, ptr.y, ptr.w, ptr.h, ptr.composed);
	ptr.drawn = true;
}

void pointerGuard(u32 x, u32 y, u32 w, u32 h)
{
	if (!ptr.drawn)
		return;
	if (x >= ptr.x + ptr.w || ptr.x >= x + w || y >= ptr.y + ptr.h ||
	    ptr.y >= y + h)
		return;
	hide();
	ptr.guarded = true;
}

void pointerRestore(void)
{
	if (!ptr.guarded)
		return;
	ptr.guarded = false;
	draw();
}

void pointerShow(bool on)
{
	if (!fbReady())
		return;
	if (on && !ptr.placed) {
		ptr.x = fbWidth() / 2;
		ptr.y = fbHeight() / 2;
		ptr.placed = true;
	}
	ptr.on = on;
	if (on)
		draw();
	else
		hide();
}

bool pointerOn(void)
{
	return ptr.on;
}

void pointerMove(s32 dx, s32 dy)
{
	if (!ptr.on || (!dx && !dy))
		return;
	s64 x = (s64)ptr.x + dx, y = (s64)ptr.y + dy;
	s64 maxX = (s64)fbWidth() - 1, maxY = (s64)fbHeight() - 1;
	x = x < 0 ? 0 : x > maxX ? maxX : x;
	y = y < 0 ? 0 : y > maxY ? maxY : y;
	if ((u32)x == ptr.x && (u32)y == ptr.y)
		return;
	hide();
	ptr.x = (u32)x;
	ptr.y = (u32)y;
	draw();
}

bool pointerPos(u32 *x, u32 *y)
{
	if (!ptr.on)
		return false;
	*x = ptr.x;
	*y = ptr.y;
	return true;
}
