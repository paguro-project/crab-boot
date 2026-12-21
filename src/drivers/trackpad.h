// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/*
 * Internal trackpad over the direct SPI HID transport. The j313 keyboard
 * speaks the message format of linux drivers/input/keyboard/applespi.c
 * (type 0x0110), so the trackpad side follows the same driver: a touchpad
 * info request (0x1020), the multitouch mode switch (0x0252, cmd 0x0102)
 * and then touchpad messages (0x0210) carrying up to 11 fingers.
 *
 * Decoded frames become input events: InputType::finger when the number
 * of contacts changes, InputType::motion with the movement of the
 * contacts' centroid, InputType::button for the click.
 */

/* SPI HID packet device byte for the trackpad (applespi.c PACKET_DEV_TPAD). */
constexpr u8 trackpadDev = 0x02;

/*
 * Sends the info request and the multitouch mode switch, polling for
 * each reply for a bounded time and printing what comes back. Needs
 * spiHidUp(). Returns true once the mode switch was acknowledged.
 */
bool trackpadInit();

/*
 * Decodes one reassembled message from the SPI HID link. Returns true
 * when the message belonged to the trackpad (data, or a reply to one of
 * the init commands), false to let the caller try other decoders.
 */
bool trackpadReport(u8 dev, const u8 *data, u32 len);

/* Decoded touchpad frames since boot (proves the decoder on hardware). */
u32 trackpadFrames();
