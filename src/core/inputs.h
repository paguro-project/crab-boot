// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/*
 * Input devices, all feeding the input ring (input.h): the internal
 * keyboard and trackpad (SPI HID, or the SIO mailbox as a fallback) and
 * the USB HID boot keyboard and mouse found by the USB enumeration.
 */

struct bootArgs;

/* Internal keyboard and trackpad. Prints to the verbose console. */
void inputsBringUp(const struct bootArgs *ba);
/* One non-blocking pass over every input device into the ring. */
void inputsPump(void);

bool inputsTrackpad(void);    /* multitouch trackpad ready */
bool inputsUsbKeyboard(void); /* a USB boot keyboard is configured */
bool inputsUsbMouse(void);    /* a USB boot mouse is configured */
/* A trackpad or a mouse: the screens show a pointer. */
bool inputsPointer(void);

/* For the USB enumeration (usbBus.cpp): one keyboard and one mouse are
 * taken, the first ones found. */
bool inputsWantKeyboard(void);
bool inputsWantMouse(void);
void inputsAttachKeyboard(u8 slot, s32 ep);
void inputsAttachMouse(u8 slot, s32 ep, u16 mps);
/* The device on `slot` was unplugged. */
void inputsRelease(u8 slot);
