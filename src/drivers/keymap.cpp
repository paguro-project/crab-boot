// SPDX-License-Identifier: GPL-2.0
#include "keymap.h"

/*
 * HID set-1 boot scancodes (HID Usage Tables, Keyboard/Keypad page)
 * for the US layout; the kblang-calibration override comes later
 * (INPUT-DRIVERS.md §3.6). Special keys reuse control codes so the
 * console can print them directly.
 *
 * Sparse tables as (scancode, character) pairs: C++ has no designated
 * array initializers, and a linear scan over ~50 entries costs nothing
 * at boot time.
 */
struct mapEntry {
	u8 code;
	u8 ch;
};

static const struct mapEntry gMap[] = {
	{ 0x04, 'a' },  { 0x05, 'b' },  { 0x06, 'c' },  { 0x07, 'd' },
	{ 0x08, 'e' },  { 0x09, 'f' },  { 0x0a, 'g' },  { 0x0b, 'h' },
	{ 0x0c, 'i' },  { 0x0d, 'j' },  { 0x0e, 'k' },  { 0x0f, 'l' },
	{ 0x10, 'm' },  { 0x11, 'n' },  { 0x12, 'o' },  { 0x13, 'p' },
	{ 0x14, 'q' },  { 0x15, 'r' },  { 0x16, 's' },  { 0x17, 't' },
	{ 0x18, 'u' },  { 0x19, 'v' },  { 0x1a, 'w' },  { 0x1b, 'x' },
	{ 0x1c, 'y' },  { 0x1d, 'z' },  { 0x1e, '1' },  { 0x1f, '2' },
	{ 0x20, '3' },  { 0x21, '4' },  { 0x22, '5' },  { 0x23, '6' },
	{ 0x24, '7' },  { 0x25, '8' },  { 0x26, '9' },  { 0x27, '0' },
	{ 0x28, keymapEnter },
	{ 0x29, keymapEsc },
	{ 0x2a, keymapBackspace },
	{ 0x2b, keymapTab },
	{ 0x2c, ' ' },
	{ 0x2d, '-' },  { 0x2e, '=' },  { 0x2f, '[' },  { 0x30, ']' },
	{ 0x31, '\\' },
	{ 0x33, ';' },  { 0x34, '\'' }, { 0x35, '`' },
	{ 0x36, ',' },  { 0x37, '.' },  { 0x38, '/' },
	/* Cursor keys: HID Usage Table 0x07 places them at 0x4f-0x52
	 * (right, left, down, up), not the 0x50-0x53 block. */
	{ 0x4f, keymapRight },
	{ 0x50, keymapLeft },
	{ 0x51, keymapDown },
	{ 0x52, keymapUp },
};

/* Shifted variants; letters are uppercased in keymapChar(). */
static const struct mapEntry gShift[] = {
	{ 0x1e, '!' },  { 0x1f, '@' },  { 0x20, '#' },  { 0x21, '$' },
	{ 0x22, '%' },  { 0x23, '^' },  { 0x24, '&' },  { 0x25, '*' },
	{ 0x26, '(' },  { 0x27, ')' },
	{ 0x2d, '_' },  { 0x2e, '+' },  { 0x2f, '{' },  { 0x30, '}' },
	{ 0x31, '|' },
	{ 0x33, ':' },  { 0x34, '"' },  { 0x35, '~' },
	{ 0x36, '<' },  { 0x37, '>' },  { 0x38, '?' },
};

static u8 lookup(const struct mapEntry *table, u32 count, u8 code)
{
	for (u32 i = 0; i < count; i++)
		if (table[i].code == code)
			return table[i].ch;
	return keymapNone;
}

u8 keymapChar(u8 scancode, u8 modifiers)
{
	u8 c = lookup(gMap, arraySize(gMap), scancode);
	if (!c)
		return keymapNone;

	bool shift = modifiers & (keymapModLshift | keymapModRshift);
	if (shift) {
		u8 shifted = lookup(gShift, arraySize(gShift), scancode);
		if (shifted)
			c = shifted;
		else if (c >= 'a' && c <= 'z')
			c -= 'a' - 'A';
	}
	return c;
}