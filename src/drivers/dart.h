// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "adt.h"

/*
 * Minimal DART for the input stack: T8110 variant, bypass only.
 *
 * With the MMU off and static buffers, making IOVA == PA means no page
 * tables are programmed at all (docs-untracked/INPUT-DRIVERS.md §3.5).
 * Register offsets and the bypass bits follow the DART T8110 map as in
 * linux drivers/iommu/apple-dart.c (dartT8110Protect 0x200,
 * dartT8110TcrOff 0x1000, BYPASS_DART BIT(1), BYPASS_DAPF BIT(2),
 * TRANSLATE_ENABLE BIT(0)).
 */

/*
 * Bypasses the DART named `name` (e.g. "dart-sio"). Returns false when
 * the node is absent or its TTBR/TCR block is locked (protect bit set),
 * which would mean iBoot owns the translation.
 */
bool dartBypassByName(const struct adt *adt, const char *name);

