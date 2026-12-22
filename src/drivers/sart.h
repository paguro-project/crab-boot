// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "adt.h"
#include "types.h"

/*
 * SART, the DMA address filter in front of the ANS (mainline
 * drivers/soc/apple/sart.c): 16 entries, each an allowed physical range.
 * Entries iBoot set up are left alone; crab-boot adds one for its own
 * buffers and removes it when done.
 */
struct sartDev {
	u64 base;
	u32 version;   /* 2 (t8103) or 3 */
	u32 protect;   /* entries in use before us */
	s32 ours;      /* our entry, -1 when none */
};

/* The SART of ADT node `name` ("sart-ans"); false when absent or of a
 * version this driver does not know. */
bool sartOpen(struct sartDev &s, const struct adt *adt, const char *name);

/* Allows [pa, pa + size): 4 KiB aligned. */
bool sartAllow(struct sartDev &s, u64 pa, u64 size);

/* Removes the entry sartAllow added. */
void sartRelease(struct sartDev &s);
