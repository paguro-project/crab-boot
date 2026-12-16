// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/*
 * Scancode → character decoding for the internal keyboard.
 *
 * Source of layout truth on Apple machines: the `kblang-calibration`
 * ADT node (hardware observation, keyboardTypes.h). This table is
 * the US HID set-1 boot scancode map (HID Usage Tables); the kblang
 * override is a later step (INPUT-DRIVERS.md §3.6).
 */

/* Returned when the scancode is not a printable character. */
constexpr u8 keymapNone = 0;

/* Modifier bits of the boot report's first byte. */
constexpr u8 keymapModLctrl = 0x01;
constexpr u8 keymapModLshift = 0x02;
constexpr u8 keymapModLalt = 0x04;
constexpr u8 keymapModLmeta = 0x08;
constexpr u8 keymapModRctrl = 0x10;
constexpr u8 keymapModRshift = 0x20;
constexpr u8 keymapModRalt = 0x40;
constexpr u8 keymapModRmeta = 0x80;

/* Special codes returned when the key is not a printable character. */
constexpr u8 keymapEnter = 0x0a;
constexpr u8 keymapTab = 0x09;
constexpr u8 keymapEsc = 0x1b;
constexpr u8 keymapBackspace = 0x08;
constexpr u8 keymapLeft = 0x81;
constexpr u8 keymapRight = 0x82;
constexpr u8 keymapDown = 0x83;
constexpr u8 keymapUp = 0x84;

/*
 * Returns the character for `scancode` with `modifiers` applied
 * (shift uppercases letters), or keymapNone for unmapped keys.
 */
u8 keymapChar(u8 scancode, u8 modifiers);