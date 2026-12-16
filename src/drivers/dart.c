// SPDX-License-Identifier: GPL-2.0
#include "dart.h"

#include "adt.h"
#include "mmio.h"

/* hardware observation (T8110 params), :232 (locked check), :736 (bypass). */
#define DART_T8110_PROTECT 0x200
#define DART_T8110_PROTECT_TTBR_TCR BIT(0)
#define DART_T8110_TCR_OFF 0x1000
#define DART_T8110_TCR_TRANSLATE_ENABLE BIT(0)
#define DART_T8110_TCR_BYPASS_DART BIT(1)
#define DART_T8110_TCR_BYPASS_DAPF BIT(2)

bool dart_bypass_by_name(const struct adt *adt, const char *name)
{
	const struct adt_node_hdr *node = adt_find_by_name(adt, name);

	if (!node)
		return false;

	u64 base = adt_reg_cell(adt, node, 0);
	if (!base)
		return false;

	/* iBoot may hold TTBR/TCR protected; then we cannot change anything. */
	if (read32(base + DART_T8110_PROTECT) & DART_T8110_PROTECT_TTBR_TCR)
		return false;

	write32(base + DART_T8110_TCR_OFF,
		DART_T8110_TCR_BYPASS_DART | DART_T8110_TCR_BYPASS_DAPF);

	u32 tcr = read32(base + DART_T8110_TCR_OFF);
	return (tcr & (DART_T8110_TCR_BYPASS_DART | DART_T8110_TCR_BYPASS_DAPF)) ==
		   (DART_T8110_TCR_BYPASS_DART | DART_T8110_TCR_BYPASS_DAPF) &&
	       !(tcr & DART_T8110_TCR_TRANSLATE_ENABLE);
}