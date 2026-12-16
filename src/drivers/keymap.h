/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CRAB_KEYMAP_H
#define CRAB_KEYMAP_H

#include "types.h"

/*
 * Scancode → character decoding for the internal keyboard.
 *
 * Source of layout truth on Apple machines: the `kblang-calibration`
 * ADT node (hardware observation, keyboard_types.h). This table is
 * the US HID set-1 boot scancode map (HID Usage Tables); the kblang
 * override is a later step (INPUT-DRIVERS.md §3.6).
 */

#define KEYMAP_NONE 0

/* Modifier bits of the boot report's first byte. */
#define KEYMAP_MOD_LCTRL 0x01
#define KEYMAP_MOD_LSHIFT 0x02
#define KEYMAP_MOD_LALT 0x04
#define KEYMAP_MOD_LMETA 0x08
#define KEYMAP_MOD_RCTRL 0x10
#define KEYMAP_MOD_RSHIFT 0x20
#define KEYMAP_MOD_RALT 0x40
#define KEYMAP_MOD_RMETA 0x80

/* Special codes returned when the key is not a printable character. */
#define KEYMAP_ENTER 0x0a
#define KEYMAP_TAB 0x09
#define KEYMAP_ESC 0x1b
#define KEYMAP_BACKSPACE 0x08
#define KEYMAP_LEFT 0x81
#define KEYMAP_RIGHT 0x82
#define KEYMAP_DOWN 0x83
#define KEYMAP_UP 0x84

/*
 * Returns the character for `scancode` with `modifiers` applied
 * (shift uppercases letters), or KEYMAP_NONE for unmapped keys.
 */
u8 keymap_char(u8 scancode, u8 modifiers);

#endif