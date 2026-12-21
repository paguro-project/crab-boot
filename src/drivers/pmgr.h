// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "adt.h"
#include "types.h"

/*
 * Apple PMGR power-state controller (mainline
 * drivers/pmdomain/apple/pmgr-pwrstate.c). Every domain is one 32-bit
 * register: PS_TARGET bits 3:0, PS_ACTUAL bits 7:4, FLAGS bits 9:8,
 * DEV_DISABLE bit 10, AUTO_ENABLE bit 28, RESET bit 31. A domain only
 * runs once its whole parent chain is ACTIVE.
 */

struct pmgrDev {
	u64 base; /* ADT reg[0] of the "pmgr" node */
};

/* Fills `p` from the "pmgr" ADT node; false when absent or reg-less. */
bool pmgrInit(struct pmgrDev *p, const struct adt *adt);

/* Reads a domain's power-state register. */
u32 pmgrRead(const struct pmgrDev *p, u32 offset);

/* True when the domain reports PS_ACTUAL == 0xf with no reset held. */
bool pmgrDomainActive(const struct pmgrDev *p, u32 offset);

/*
 * Drives the domain to ACTIVE and enables auto-PM (the power_on path of
 * the mainline driver). False when PS_ACTUAL never reaches 0xf in
 * 100 ms.
 */
bool pmgrPowerOn(struct pmgrDev *p, u32 offset);

/*
 * Clears RESET and DEV_DISABLE (the mainline reset-deassert path).
 * iBoot may hand the coprocessor over held in reset, which keeps a
 * started CPU from fetching instructions.
 */
void pmgrResetDeassert(struct pmgrDev *p, u32 offset);

/*
 * ADT-driven PMGR (observed on hardware): domain addresses come
 * from the pmgr node's "ps-regs"/"ps-groups" and "devices" tables, and
 * the device ids from each peripheral node's "clock-gates" property.
 * DT unit addresses are SoC knowledge; these tables are the board
 * truth, which matters when a domain refuses to power on at a hardcoded
 * offset.
 */
struct pmgrAdt {
	const struct adtNodeHdr *node = nullptr;
	const struct adtNodeHdr *parent = nullptr;
	const u32 *psRegs = nullptr; /* 3 u32 per entry: reg cell, offset */
	u32 psRegsCount = 0;
	bool useGroups = false;      /* "ps-groups" instead of "ps-regs" */
	const u8 *devices = nullptr; /* packed 48-byte pmgr_device entries */
	u32 deviceCount = 0;
	bool u8id = false;           /* ids are u8 (id1) not u16 (id2) */
};

bool pmgrAdtInit(struct pmgrAdt *p, const struct adt *adt);

/* Drives every domain the node's "clock-gates" lists to ACTIVE, parents
 * first. */
bool pmgrAdtPowerEnable(const struct pmgrAdt *p, const struct adt *adt,
			const char *nodeName);