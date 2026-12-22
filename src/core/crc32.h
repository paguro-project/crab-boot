// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/*
 * CRC-32 (IEEE 802.3: polynomial 0x04c11db7 reflected, initial value and
 * final xor 0xffffffff), the one UEFI's GPT and zlib use, and the one
 * the NVRAM v3 store keeps per variable (asahi-nvram apple-nvram/src/v3.rs
 * uses crc32fast). Bit by bit: the inputs are a few KiB at most.
 */
u32 crc32Ieee(const u8 *p, u32 len);
