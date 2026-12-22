// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "adt.h"
#include "types.h"

/*
 * Apple SPMI controller, polled (mainline
 * drivers/spmi/spmi-apple-controller.c): a command FIFO and a reply
 * FIFO. crab-boot only uses the extended-long commands (16-bit register
 * address, 1..8 bytes) to reach the PMU's scratch cells (power.h).
 */
struct spmiDev {
	u64 base;
	u32 statusOff, cmdOff, replyOff;
	u32 rxEmpty, txEmpty; /* status bits */
};

/* The controller of ADT node `node` (a "nub-spmi*" child of arm-io).
 * False when it has no reg. */
bool spmiOpen(struct spmiDev &s, const struct adt *adt,
	      const struct adtNodeHdr *node);

/* A controller at `base` with the t8103 register layout (status 0x0,
 * command 0x4, reply 0x8), as Linux's spmi-apple-controller.c uses it. */
void spmiOpenBase(struct spmiDev &s, u64 base);

bool spmiReadLong(struct spmiDev &s, u8 sid, u16 reg, u8 *buf, u32 len);
bool spmiWriteLong(struct spmiDev &s, u8 sid, u16 reg, const u8 *buf,
		   u32 len);
