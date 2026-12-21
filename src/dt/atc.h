// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "adt.h"
#include "types.h"

/*
 * USB-C PHY (atcphy) calibration for Linux. The mainline driver
 * (drivers/phy/apple/atc.c) applies register tunables it reads from the
 * PHY's device tree node, as offset/mask/value triples:
 *   apple,tunable-axi2af, -common-a, -common-b,
 *   apple,tunable-lane{0,1}-{usb,cio,dp}
 * and fails to probe without them (then dwc3 never gets its reset and
 * USB stays down). They come from iBoot's ADT ("tunable_*" properties of
 * /arm-io/atc-phyN) and, for common-a, from eFuse bits. Only reads: the
 * ADT and the fuse words.
 */

struct atcResult {
	u32 phys;        /* PHY nodes filled */
	u32 triples;     /* tunables written, all PHYs */
	const char *err; /* first problem, nullptr if none */
};

/* `fdt` open with room to grow. Never fails the boot: a PHY whose data
 * is incomplete is left without tunables (USB2 at most). */
struct atcResult dtSetAtcTunables(void *fdt, const struct adt *adt);
