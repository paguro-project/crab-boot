// SPDX-License-Identifier: GPL-2.0
/*
 * SART (sart.h). Registers, mainline drivers/soc/apple/sart.c:
 *   v2: CONFIG(i) 0x00 + 4i (flags 31:24, size in 4 KiB pages 23:0),
 *       PADDR(i) 0x40 + 4i (address >> 12); allow flags 0xff
 *   v3: CONFIG(i) 0x00 + 4i (flags), PADDR(i) 0x40 + 4i,
 *       SIZE(i) 0x80 + 4i (pages, 29:0); allow flags 0xff
 * The version is the ADT's "sart-version".
 */
#include "sart.h"

#include "mmio.h"
#include "printf.h"

namespace {

constexpr u32 entries = 16;
constexpr u32 flagsAllow = 0xff;

u32 config(const struct sartDev &s, u32 i)
{
	return read32(s.base + 4 * i);
}

u32 flagsOf(const struct sartDev &s, u32 i)
{
	u32 c = config(s, i);
	return s.version == 2 ? c >> 24 : c & 0xff;
}

void setEntry(const struct sartDev &s, u32 i, u32 flags, u64 pa, u64 size)
{
	u32 pages = (u32)(size >> 12);
	write32(s.base + 0x40 + 4 * i, (u32)(pa >> 12));
	if (s.version == 2) {
		write32(s.base + 4 * i, flags << 24 | (pages & 0xffffff));
	} else {
		write32(s.base + 0x80 + 4 * i, pages & 0x3fffffff);
		write32(s.base + 4 * i, flags);
	}
}

} // namespace

bool sartOpen(struct sartDev &s, const struct adt *adt, const char *name)
{
	const struct adtNodeHdr *n = adtFindByName(adt, name);
	if (!n)
		return false;
	s.base = adtRegPa(adt, n, adtParent(adt, n), 0);
	s.version = adtGetU32(adt, n, "sart-version", 0);
	s.ours = -1;
	s.protect = 0;
	if (!s.base || (s.version != 2 && s.version != 3)) {
		printf("sart: %s version %u not supported\n", name, s.version);
		return false;
	}
	for (u32 i = 0; i < entries; i++)
		if (flagsOf(s, i))
			s.protect |= 1u << i;
	printf("sart: %s v%u at 0x%llx, entries in use 0x%04x\n", name,
	       s.version, s.base, s.protect);
	return true;
}

bool sartAllow(struct sartDev &s, u64 pa, u64 size)
{
	if ((pa | size) & 0xfff || s.ours >= 0 || !size)
		return false;
	u64 maxPages = s.version == 2 ? 0xffffff : 0x3fffffff;
	if ((size >> 12) > maxPages || (pa >> 12) > 0xffffffffull)
		return false;
	for (u32 i = 0; i < entries; i++) {
		if ((s.protect >> i) & 1 || flagsOf(s, i))
			continue;
		setEntry(s, i, flagsAllow, pa, size);
		s.ours = (s32)i;
		return true;
	}
	printf("sart: no free entry\n");
	return false;
}

void sartRelease(struct sartDev &s)
{
	if (s.ours < 0)
		return;
	setEntry(s, (u32)s.ours, 0, 0, 0);
	s.ours = -1;
}
