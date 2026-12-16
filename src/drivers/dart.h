/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CRAB_DART_H
#define CRAB_DART_H

#include "adt.h"

/*
 * Minimal DART for the input stack: T8110 variant, bypass only.
 *
 * With the MMU off and static buffers, making IOVA == PA means no page
 * tables are programmed at all (docs-untracked/INPUT-DRIVERS.md §3.5).
 * Register offsets and the bypass bits follow hardware observation
 * (DART_T8110_PROTECT 0x200, DART_T8110_TCR_OFF 0x1000, BYPASS_DART
 * BIT(1), BYPASS_DAPF BIT(2), TRANSLATE_ENABLE BIT(0)).
 */

/*
 * Bypasses the DART named `name` (e.g. "dart-sio"). Returns false when
 * the node is absent or its TTBR/TCR block is locked (protect bit set),
 * which would mean iBoot owns the translation.
 */
bool dart_bypass_by_name(const struct adt *adt, const char *name);

#endif