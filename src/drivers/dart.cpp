// SPDX-License-Identifier: GPL-2.0
#include "dart.h"

#include "adt.h"
#include "mmio.h"

/* DART T8110 map: linux drivers/iommu/apple-dart.c (PROTECT/TCR/bypass). */
constexpr u32 dartT8110Protect = 0x200;
constexpr u32 dartT8110ProtectTtbrTcr = bit(0);
constexpr u32 dartT8110TcrOff = 0x1000;
constexpr u32 dartT8110TcrTranslateEnable = bit(0);
constexpr u32 dartT8110TcrBypassDart = bit(1);
constexpr u32 dartT8110TcrBypassDapf = bit(2);

bool dartBypassByName(const struct adt *adt, const char *name)
{
	const struct adtNodeHdr *node = adtFindByName(adt, name);

	if (!node)
		return false;

	u64 base = adtRegPa(adt, node, adtParent(adt, node), 0);
	if (!base)
		return false;

	/* iBoot may hold TTBR/TCR protected; then we cannot change anything. */
	if (read32(base + dartT8110Protect) & dartT8110ProtectTtbrTcr)
		return false;

	write32(base + dartT8110TcrOff,
		dartT8110TcrBypassDart | dartT8110TcrBypassDapf);

	u32 tcr = read32(base + dartT8110TcrOff);
	return (tcr & (dartT8110TcrBypassDart | dartT8110TcrBypassDapf)) ==
		   (dartT8110TcrBypassDart | dartT8110TcrBypassDapf) &&
	       !(tcr & dartT8110TcrTranslateEnable);
}