// SPDX-License-Identifier: GPL-2.0
#include "pmgr.h"

#include "adt.h"
#include "mmio.h"
#include "printf.h"
#include "sysreg.h"

constexpr u32 pmgrReset = bit(31);
constexpr u32 pmgrAutoEnable = bit(28);
constexpr u32 pmgrDevDisable = bit(10);
constexpr u32 pmgrFlags = bit(9) | bit(8);
constexpr u32 pmgrActualShift = 4;
constexpr u32 pmgrActive = 0xf;
constexpr u32 pmgrSetTimeoutMs = 100;

bool pmgrInit(struct pmgrDev *p, const struct adt *adt)
{
	const struct adtNodeHdr *node = adtFindByName(adt, "pmgr");

	if (!node)
		return false;

	u64 base = adtRegPa(adt, node, adtParent(adt, node), 0);
	if (!base)
		return false;

	p->base = base;
	return true;
}

u32 pmgrRead(const struct pmgrDev *p, u32 offset)
{
	return read32(p->base + offset);
}

bool pmgrDomainActive(const struct pmgrDev *p, u32 offset)
{
	u32 reg = pmgrRead(p, offset);

	return ((reg >> pmgrActualShift) & pmgrActive) == pmgrActive &&
	       !(reg & (pmgrReset | pmgrDevDisable));
}

bool pmgrPowerOn(struct pmgrDev *p, u32 offset)
{
	u32 reg = pmgrRead(p, offset);

	/* iBoot leaves DEV_DISABLE set on domains it never used and PS_TARGET
	 * writes are ignored while it is set; the mainline driver only clears
	 * it in reset-deassert, so clear it here too (5th boot: the whole
	 * atc0 USB complex read 0x00000000 and refused to power on). */
	reg &= ~pmgrDevDisable;
	reg &= ~(pmgrAutoEnable | pmgrFlags | pmgrActive);
	reg |= pmgrActive;
	write32(p->base + offset, reg);

	u64 start = timerMs();
	while (((pmgrRead(p, offset) >> pmgrActualShift) & pmgrActive) !=
	       pmgrActive) {
		if (timerMs() - start >= pmgrSetTimeoutMs)
			return false;
	}

	reg = pmgrRead(p, offset);
	reg &= ~pmgrFlags;
	reg |= pmgrAutoEnable;
	write32(p->base + offset, reg);
	return true;
}

void pmgrResetDeassert(struct pmgrDev *p, u32 offset)
{
	u32 reg = pmgrRead(p, offset);

	reg &= ~(pmgrFlags | pmgrReset | pmgrDevDisable);
	write32(p->base + offset, reg);
}

/* ---- ADT-driven addressing (pmgr node tables, observed on hardware) ---- */

/* One entry of the pmgr node's "devices" table (48-byte entries, byte
 * layout observed on hardware). */
#pragma pack(push, 1)
struct pmgrDevice {
	u8 flags;
	u16 unk1;
	u8 id1;
	u8 parents[4]; /* u8 pair (u8id) or u16 pair */
	u8 unk3[2];
	u8 addrOffset;
	u8 psregIdx;
	u8 unk4[4];
	u32 groupAndOffset; /* offset:24 | group:8 */
	u8 unk5[6];
	u16 id2;
	u8 unk6[4];
	char name[16];
};
#pragma pack(pop)
static_assert(sizeof(struct pmgrDevice) == 48);

constexpr u8 pmgrFlagVirtual = 0x10;

static u32 le32(const u8 *p)
{
	return u32(p[0]) | (u32(p[1]) << 8) | (u32(p[2]) << 16) |
	       (u32(p[3]) << 24);
}

bool pmgrAdtInit(struct pmgrAdt *p, const struct adt *adt)
{
	p->node = adtFindByName(adt, "pmgr");
	if (!p->node)
		return false;
	p->parent = adtParent(adt, p->node);

	const struct adtProp *ps = adtGetProp(adt, p->node, "ps-regs");
	if (!ps || ps->length < 12) {
		ps = adtGetProp(adt, p->node, "ps-groups");
		if (!ps || ps->length < 12)
			return false;
		p->useGroups = true;
	}
	p->psRegs = reinterpret_cast<const u32 *>(ps->value);
	p->psRegsCount = ps->length / 12;

	const struct adtProp *devs = adtGetProp(adt, p->node, "devices");
	if (!devs || devs->length == 0)
		return false;
	p->devices = devs->value;
	p->deviceCount = devs->length / sizeof(struct pmgrDevice);
	if (p->deviceCount >= 2) {
		const struct pmgrDevice *d =
			reinterpret_cast<const struct pmgrDevice *>(p->devices);
		p->u8id = d[0].id1 != d[1].id1;
	}
	return true;
}

static const struct pmgrDevice *pmgrFind(const struct pmgrAdt *p, u32 id)
{
	for (u32 i = 0; i < p->deviceCount; i++) {
		const struct pmgrDevice &d =
			reinterpret_cast<const struct pmgrDevice *>(
				p->devices)[i];
		if ((p->u8id ? d.id1 : d.id2) == id)
			return &d;
	}
	return nullptr;
}

static u64 pmgrPsregAddr(const struct pmgrAdt *p, const struct adt *adt,
			 u32 idx)
{
	u64 base = adtRegPa(adt, p->node, p->parent, le32(
			reinterpret_cast<const u8 *>(p->psRegs) + idx * 12));
	return base + le32(reinterpret_cast<const u8 *>(p->psRegs) + idx * 12 +
			   4);
}

static u64 pmgrDevAddr(const struct pmgrAdt *p, const struct adt *adt,
		       const struct pmgrDevice &d)
{
	if (p->useGroups) {
		u64 addr = pmgrPsregAddr(p, adt, d.groupAndOffset >> 24);
		return addr + (d.groupAndOffset & 0xffffff);
	}
	return pmgrPsregAddr(p, adt, d.psregIdx) + (u64(d.addrOffset) << 3);
}

/* Same mask as the mainline pmgr-pwrstate.c power_on, poll PS_ACTUAL;
 * DEV_DISABLE cleared as a safety net on top. */
static bool pmgrSetMode(u64 addr, u32 target)
{
	u32 reg = read32(addr);

	reg &= ~pmgrDevDisable;
	reg &= ~(pmgrAutoEnable | pmgrFlags | 0xf);
	reg |= target;
	write32(addr, reg);

	u64 start = timerMs();
	while (((read32(addr) >> pmgrActualShift) & pmgrActive) != target) {
		if (timerMs() - start >= pmgrSetTimeoutMs)
			return false;
	}
	return true;
}

static bool pmgrSetModeRec(const struct pmgrAdt *p, const struct adt *adt,
			   u32 id, u32 target, bool recurse)
{
	if (!id)
		return false;
	const struct pmgrDevice *d = pmgrFind(p, id);
	if (!d) {
		printf("pmgr: device id %u not in the ADT table\n", id);
		return false;
	}

	const bool virtualDev = d->flags & pmgrFlagVirtual;
	if (recurse) {
		u32 parents[2];
		if (p->u8id) {
			parents[0] = d->parents[0];
			parents[1] = d->parents[1];
		} else {
			parents[0] = le32(d->parents) & 0xffff;
			parents[1] = le32(d->parents + 2) & 0xffff;
		}
		for (u32 i = 0; i < 2; i++)
			if (parents[i] &&
			    !pmgrSetModeRec(p, adt, parents[i], target, true))
				return false;
	}

	if (!virtualDev) {
		u64 addr = pmgrDevAddr(p, adt, *d);
		if (!pmgrSetMode(addr, target)) {
			printf("pmgr: %.16s (id %u) at 0x%llx stuck at 0x%08x\n",
			       d->name, id, addr, read32(addr));
			return false;
		}
	}
	return true;
}

bool pmgrAdtPowerEnable(const struct pmgrAdt *p, const struct adt *adt,
			const char *nodeName)
{
	const struct adtNodeHdr *node = adtFindByName(adt, nodeName);
	if (!node)
		return false;
	const struct adtProp *cg = adtGetProp(adt, node, "clock-gates");
	if (!cg || cg->length < 4)
		return false;

	const u32 count = cg->length / 4;
	for (u32 i = 0; i < count; i++) {
		const u32 v = le32(cg->value + i * 4);
		/* Single-die j313: only die 0 ids are meaningful. */
		if (((v >> 28) & 0xf) != 0)
			continue;
		if (!pmgrSetModeRec(p, adt, v & 0xffff, pmgrActive, true))
			return false;
	}
	return true;
}