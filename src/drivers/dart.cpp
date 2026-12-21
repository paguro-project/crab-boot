// SPDX-License-Identifier: GPL-2.0
#include "dart.h"

#include "adt.h"
#include "mmio.h"
#include "string.h"

/* Common registers (linux drivers/iommu/apple-dart.c). */
constexpr u32 dartParams2 = 0x04;
constexpr u32 dartParams2BypassSupport = bit(0);

/* T8020 map, used by T8103 (apple_dart_hw_t8103: 16 streams). */
constexpr u32 t8020Config = 0x60;
constexpr u32 t8020ConfigLock = bit(15);
constexpr u32 t8020StreamsEnable = 0xfc;
constexpr u32 t8020Tcr = 0x100;
constexpr u32 t8020TcrTranslateEnable = bit(7);
constexpr u32 t8020TcrBypassDart = bit(8);
constexpr u32 t8020TcrBypassDapf = bit(12);
constexpr u32 t8020Streams = 16;
constexpr u32 maxInstances = 4;

/* T8110 map. */
constexpr u32 t8110Params4 = 0x0c;
constexpr u32 t8110Params4NumSidsMask = 0x1ff;
constexpr u32 t8110Protect = 0x200;
constexpr u32 t8110ProtectTtbrTcr = bit(0);
constexpr u32 t8110EnableStreams = 0xc00;
constexpr u32 t8110Tcr = 0x1000;
constexpr u32 t8110TcrTranslateEnable = bit(0);
constexpr u32 t8110TcrBypassDart = bit(1);
constexpr u32 t8110TcrBypassDapf = bit(2);

struct dartMap {
	u32 lock, lockBit, enableStreams, tcr;
	u32 translateEnable, bypass;
};

static const dartMap mapT8020 = {
	t8020Config, t8020ConfigLock, t8020StreamsEnable, t8020Tcr,
	t8020TcrTranslateEnable, t8020TcrBypassDart | t8020TcrBypassDapf,
};

static const dartMap mapT8110 = {
	t8110Protect, t8110ProtectTtbrTcr, t8110EnableStreams, t8110Tcr,
	t8110TcrTranslateEnable, t8110TcrBypassDart | t8110TcrBypassDapf,
};

const char *dartResultName(DartResult r)
{
	switch (r) {
	case DartResult::ok: return "ok";
	case DartResult::missing: return "node or reg missing";
	case DartResult::unknownType: return "unknown DART type";
	case DartResult::noBypass: return "bypass not supported";
	case DartResult::locked: return "locked by iBoot";
	case DartResult::verifyFailed: return "TCR did not take bypass";
	}
	return "?";
}

/* One DART instance (one reg entry): every stream in bypass. */
static DartResult bypassOne(u64 base, const dartMap *m, bool t8110)
{
	u32 streams = t8110 ? read32(base + t8110Params4) &
				      t8110Params4NumSidsMask
			    : t8020Streams;
	if (!streams || streams > 256)
		return DartResult::unknownType;

	if (!(read32(base + dartParams2) & dartParams2BypassSupport))
		return DartResult::noBypass;
	if (read32(base + m->lock) & m->lockBit)
		return DartResult::locked;

	for (u32 i = 0; i < (streams + 31) / 32; i++)
		write32(base + m->enableStreams + 4 * i, ~0u);
	for (u32 sid = 0; sid < streams; sid++)
		write32(base + m->tcr + 4 * sid, m->bypass);

	for (u32 sid = 0; sid < streams; sid++) {
		u32 tcr = read32(base + m->tcr + 4 * sid);
		if ((tcr & m->bypass) != m->bypass || (tcr & m->translateEnable))
			return DartResult::verifyFailed;
	}
	return DartResult::ok;
}

DartResult dartBypassByName(const struct adt *adt, const char *name,
			    u32 *instances)
{
	if (instances)
		*instances = 0;
	const struct adtNodeHdr *node = adtFindByName(adt, name);
	if (!node)
		return DartResult::missing;

	const struct adtProp *compat = adtGetProp(adt, node, "compatible");
	const dartMap *m = nullptr;
	bool t8110 = false;
	if (compat && blobContains(compat->value, compat->length, "t8020")) {
		m = &mapT8020;
	} else if (compat &&
		   blobContains(compat->value, compat->length, "t8110")) {
		m = &mapT8110;
		t8110 = true;
	}
	if (!m)
		return DartResult::unknownType;

	/* A node can hold several DART instances, one per reg entry (the
	 * USB controller's DMA goes through the second one on j313). */
	const struct adtNodeHdr *parent = adtParent(adt, node);
	u32 n = 0;
	for (u32 i = 0; i < maxInstances; i++) {
		u64 base = adtRegPa(adt, node, parent, i);
		if (!base)
			break;
		DartResult r = bypassOne(base, m, t8110);
		if (r != DartResult::ok)
			return r;
		n++;
		if (instances)
			*instances = n;
	}
	return n ? DartResult::ok : DartResult::missing;
}
