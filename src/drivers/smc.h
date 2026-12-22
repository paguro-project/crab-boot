// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "adt.h"
#include "types.h"

/*
 * System Management Controller: an RTKit coprocessor ("smc" in the ADT)
 * whose application endpoint 0x20 reads and writes four-character keys
 * (mainline drivers/mfd/macsmc.c). crab-boot only writes MBSE, the key
 * that powers the Mac off or restarts it (power.h). The message buffer
 * is in the SMC's SRAM, Device memory here.
 */

/* Four-character key as the SMC numbers it: big-endian ASCII
 * (include/linux/mfd/macsmc.h, SMC_KEY). */
constexpr u32 smcKey(const char (&k)[5])
{
	return (u32)(u8)k[0] << 24 | (u32)(u8)k[1] << 16 | (u32)(u8)k[2] << 8 |
	       (u32)(u8)k[3];
}

/* Wakes the SMC firmware and asks for its message buffer. */
bool smcOpen(const struct adt *adt, const char **why);
bool smcReady(void);

/* Writes a 4-byte key (little-endian value, as macsmc.c's
 * apple_smc_write_u32). False on timeout or an error result. */
bool smcWriteU32(u32 key, u32 value);

/* Quiesces the SMC firmware so the next owner can wake it again. */
void smcClose(void);
