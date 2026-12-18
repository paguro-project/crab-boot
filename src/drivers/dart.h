// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "adt.h"

/*
 * Minimal DART for the input stack: bypass only, so IOVA == PA for the
 * static buffers and no page tables are needed (the MMU is off).
 *
 * Two register maps, picked from the node's "compatible": "dart,t8020"
 * (T8103/M1, e.g. dart-sio and dart-usb on j313) and "dart,t8110".
 * Offsets and bits follow linux drivers/iommu/apple-dart.c.
 */

enum class DartResult {
	ok,
	missing,      /* no node or no reg */
	unknownType,  /* compatible is neither t8020 nor t8110 */
	noBypass,     /* PARAMS2 says bypass is unsupported */
	locked,       /* iBoot locked the configuration until reboot */
	verifyFailed, /* TCR did not read back as bypass */
};

const char *dartResultName(DartResult r);

/* Puts every stream of every instance (reg entry) of the DART named
 * `name` (e.g. "dart-sio") in bypass; `instances` gets how many were
 * set up. */
DartResult dartBypassByName(const struct adt *adt, const char *name,
			    u32 *instances = nullptr);
