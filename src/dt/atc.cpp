// SPDX-License-Identifier: GPL-2.0
/*
 * USB-C PHY tunables from the ADT into the Linux device tree (see atc.h).
 *
 * ADT side (boot/src/kboot_atc.c): /arm-io/atc-phyN, compatible
 * "atc-phy,t8103", carries "tunable_*" properties, each an array of
 * { u32 offset:24, size:8; u32 mask; u32 value } little-endian records
 * relative to one register block of the PHY. reg[0] of the ADT node is
 * the PHY's USB2 block, which is reg[3] ("usb2phy") of the Linux node:
 * that address pairs the two. Fuse bits fill apple,tunable-common-a.
 *
 * Linux side (drivers/soc/apple/tunable.c): each property is big-endian
 * u32 triples offset, mask, value, the offset relative to the "core"
 * register block (or "axi2af" for apple,tunable-axi2af).
 */

#include "atc.h"

#include "mmio.h"
#include "string.h"

extern "C" {
#include "libfdt/libfdt.h"
}

namespace {

struct tunableInfo {
	const char *adtName;
	const char *fdtName;
	u32 regOffset;
	u32 regSize;
	bool required;
};

/* t8103 (M1) table of kboot_atc.c atc_tunables. */
const tunableInfo kTunables[] = {
	{ "tunable_ATC0AXI2AF", "apple,tunable-axi2af", 0x0, 0x4000, true },
	{ "tunable_ATC_FABRIC", "apple,tunable-common-b", 0x45000, 0x4000, true },
	{ "tunable_USB_ACIOPHY_TOP", "apple,tunable-common-b", 0x0, 0x4000, true },
	{ "tunable_AUS_CMN_SHM", "apple,tunable-common-b", 0xa00, 0x4000, true },
	{ "tunable_AUS_CMN_TOP", "apple,tunable-common-b", 0x800, 0x4000, true },
	{ "tunable_AUSPLL_CORE", "apple,tunable-common-b", 0x2200, 0x4000, true },
	{ "tunable_AUSPLL_TOP", "apple,tunable-common-b", 0x2000, 0x4000, true },
	{ "tunable_CIO3PLL_CORE", "apple,tunable-common-b", 0x2a00, 0x4000, true },
	{ "tunable_CIO3PLL_TOP", "apple,tunable-common-b", 0x2800, 0x4000, true },
	{ "tunable_CIO_CIO3PLL_TOP", "apple,tunable-common-b", 0x2800, 0x4000, false },
	{ "tunable_DP_LN0_AUSPMA_TX_TOP", "apple,tunable-lane0-dp", 0xc000, 0x1000, true },
	{ "tunable_DP_LN1_AUSPMA_TX_TOP", "apple,tunable-lane1-dp", 0x13000, 0x1000, true },
	{ "tunable_USB_LN0_AUSPMA_TX_TOP", "apple,tunable-lane0-usb", 0xc000, 0x1000, true },
	{ "tunable_USB_LN0_AUSPMA_RX_TOP", "apple,tunable-lane0-usb", 0x9000, 0x1000, true },
	{ "tunable_USB_LN0_AUSPMA_RX_SHM", "apple,tunable-lane0-usb", 0xb000, 0x1000, true },
	{ "tunable_USB_LN0_AUSPMA_RX_EQ", "apple,tunable-lane0-usb", 0xa000, 0x1000, true },
	{ "tunable_USB_LN1_AUSPMA_TX_TOP", "apple,tunable-lane1-usb", 0x13000, 0x1000, true },
	{ "tunable_USB_LN1_AUSPMA_RX_TOP", "apple,tunable-lane1-usb", 0x10000, 0x1000, true },
	{ "tunable_USB_LN1_AUSPMA_RX_SHM", "apple,tunable-lane1-usb", 0x12000, 0x1000, true },
	{ "tunable_USB_LN1_AUSPMA_RX_EQ", "apple,tunable-lane1-usb", 0x11000, 0x1000, true },
	{ "tunable_CIO_LN0_AUSPMA_TX_TOP", "apple,tunable-lane0-cio", 0xc000, 0x1000, true },
	{ "tunable_CIO_LN0_AUSPMA_RX_TOP", "apple,tunable-lane0-cio", 0x9000, 0x1000, true },
	{ "tunable_CIO_LN0_AUSPMA_RX_SHM", "apple,tunable-lane0-cio", 0xb000, 0x1000, true },
	{ "tunable_CIO_LN0_AUSPMA_RX_EQ", "apple,tunable-lane0-cio", 0xa000, 0x1000, true },
	{ "tunable_CIO_LN1_AUSPMA_TX_TOP", "apple,tunable-lane1-cio", 0x13000, 0x1000, true },
	{ "tunable_CIO_LN1_AUSPMA_RX_TOP", "apple,tunable-lane1-cio", 0x10000, 0x1000, true },
	{ "tunable_CIO_LN1_AUSPMA_RX_SHM", "apple,tunable-lane1-cio", 0x12000, 0x1000, true },
	{ "tunable_CIO_LN1_AUSPMA_RX_EQ", "apple,tunable-lane1-cio", 0x11000, 0x1000, true },
};

/* The Linux property names, each written once (libfdt appends move the
 * whole tree tail, which is slow with the MMU off). */
const char *const kFdtNames[] = {
	"apple,tunable-axi2af",    "apple,tunable-common-b",
	"apple,tunable-lane0-dp",  "apple,tunable-lane1-dp",
	"apple,tunable-lane0-usb", "apple,tunable-lane1-usb",
	"apple,tunable-lane0-cio", "apple,tunable-lane1-cio",
};

/* Register offsets and fields the fuse bits go to (kboot_atc.c). */
constexpr u32 cio3pllDcoNctrl = 0x2a38;
constexpr u32 cio3pllFracnCan = 0x2aa4;
constexpr u32 cio3pllDtcVreg = 0x2a20;
constexpr u32 ausCommonShimBlkVreg = 0x0a04;
constexpr u32 auspllDcoEfuseSpare = 0x222c;
constexpr u32 auspllFracnCan = 0x22a4;
constexpr u32 auspllClkoutDtcVreg = 0x2220;

constexpr u32 genmask(u32 h, u32 l)
{
	return (~0u >> (31 - h)) & (~0u << l);
}

struct fuseInfo {
	u64 addr;
	u8 bit, len;
	u32 regOffset, regMask;
};

const fuseInfo kFusesPort0[] = {
	{ 0x23d2bc434, 9, 6, cio3pllDcoNctrl, genmask(6, 0) },
	{ 0x23d2bc434, 15, 6, cio3pllDcoNctrl, genmask(23, 17) },
	{ 0x23d2bc434, 21, 2, cio3pllFracnCan, genmask(18, 17) },
	{ 0x23d2bc434, 23, 3, cio3pllDtcVreg, genmask(16, 14) },
	{ 0x23d2bc434, 4, 5, ausCommonShimBlkVreg, genmask(6, 2) },
	{ 0x23d2bc430, 29, 2, auspllDcoEfuseSpare, genmask(10, 9) },
	{ 0x23d2bc430, 26, 3, auspllDcoEfuseSpare, genmask(14, 12) },
	{ 0x23d2bc434, 2, 2, auspllFracnCan, genmask(18, 17) },
	{ 0x23d2bc430, 31, 3, auspllClkoutDtcVreg, genmask(16, 14) },
	{ 0x23d2bc434, 4, 5, ausCommonShimBlkVreg, genmask(6, 2) },
};

const fuseInfo kFusesPort1[] = {
	{ 0x23d2bc438, 19, 6, cio3pllDcoNctrl, genmask(6, 0) },
	{ 0x23d2bc438, 25, 6, cio3pllDcoNctrl, genmask(23, 17) },
	{ 0x23d2bc438, 31, 1, cio3pllFracnCan, genmask(18, 17) },
	{ 0x23d2bc438, 14, 5, ausCommonShimBlkVreg, genmask(6, 2) },
	{ 0x23d2bc43c, 0, 1, cio3pllFracnCan, genmask(18, 17) },
	{ 0x23d2bc43c, 1, 3, cio3pllDtcVreg, genmask(16, 14) },
	{ 0x23d2bc438, 7, 2, auspllDcoEfuseSpare, genmask(10, 9) },
	{ 0x23d2bc438, 4, 3, auspllDcoEfuseSpare, genmask(14, 12) },
	{ 0x23d2bc438, 12, 2, auspllFracnCan, genmask(18, 17) },
	{ 0x23d2bc438, 9, 3, auspllClkoutDtcVreg, genmask(16, 14) },
	{ 0x23d2bc438, 14, 4, ausCommonShimBlkVreg, genmask(6, 2) },
};

/* Room for one property's triples (the largest, common-b, has a few
 * hundred on t8103). */
constexpr u32 maxWords = 3 * 2048;
alignas(8) fdt32_t gWords[maxWords];

u32 le32At(const u8 *p)
{
	return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

bool compatHas(const struct adtProp *p, const char *s)
{
	if (!p)
		return false;
	u32 n = (u32)strlen(s);
	for (u32 i = 0; i + n <= p->length;) {
		if (!memcmp(p->value + i, s, n) &&
		    (i + n == p->length || p->value[i + n] == 0))
			return true;
		while (i < p->length && p->value[i])
			i++;
		i++;
	}
	return false;
}

/* Fuse words are read as aligned 32-bit loads only; other sizes fault. */
u32 readFuse(const fuseInfo &f)
{
	u64 v = (u64)read32(f.addr) | (u64)read32(f.addr + 4) << 32;
	v = (v >> f.bit) & ((1ull << f.len) - 1);
	return (u32)(v << __builtin_ctz(f.regMask)) & f.regMask;
}

int putWords(void *fdt, int node, const char *name, u32 n)
{
	return fdt_setprop(fdt, node, name, gWords, n * sizeof(fdt32_t));
}

void dropProps(void *fdt, int node)
{
	for (const char *n : kFdtNames)
		fdt_delprop(fdt, node, n);
	fdt_delprop(fdt, node, "apple,tunable-common-a");
}

/* Fills one Linux PHY node from ADT node `a`. */
bool fillPhy(void *fdt, int node, const struct adt *adt,
	     const struct adtNodeHdr *a, u32 port, struct atcResult &r)
{
	/* common-a: fuse values for this port. */
	const fuseInfo *fuses = port ? kFusesPort1 : kFusesPort0;
	u32 nf = port ? arraySize(kFusesPort1) : arraySize(kFusesPort0);
	u32 w = 0;
	for (u32 i = 0; i < nf; i++) {
		gWords[w++] = cpu_to_fdt32(fuses[i].regOffset);
		gWords[w++] = cpu_to_fdt32(fuses[i].regMask);
		gWords[w++] = cpu_to_fdt32(readFuse(fuses[i]));
	}
	if (putWords(fdt, node, "apple,tunable-common-a", w) < 0) {
		r.err = "no room in the device tree";
		return false;
	}
	r.triples += nf;

	for (const char *fdtName : kFdtNames) {
		w = 0;
		for (const tunableInfo &t : kTunables) {
			if (strcmp(t.fdtName, fdtName))
				continue;
			const struct adtProp *p = adtGetProp(adt, a, t.adtName);
			if (!p) {
				if (t.required) {
					r.err = "an ADT tunable is missing";
					return false;
				}
				continue;
			}
			if (p->length % 12) {
				r.err = "an ADT tunable has a bad length";
				return false;
			}
			for (u32 k = 0; k < p->length; k += 12) {
				u32 word = le32At(p->value + k);
				u32 off = word & 0xffffff, size = word >> 24;
				if (size != 32 || (off & 3) ||
				    off + 4 > t.regSize) {
					r.err = "an ADT tunable is out of range";
					return false;
				}
				if (w + 3 > maxWords) {
					r.err = "too many ADT tunables";
					return false;
				}
				gWords[w++] = cpu_to_fdt32(off + t.regOffset);
				gWords[w++] = cpu_to_fdt32(le32At(p->value + k + 4));
				gWords[w++] = cpu_to_fdt32(le32At(p->value + k + 8));
			}
		}
		if (putWords(fdt, node, fdtName, w) < 0) {
			r.err = "no room in the device tree";
			return false;
		}
		r.triples += w / 3;
	}
	return true;
}

/* reg entry `index` of a Linux node (#address-cells = #size-cells = 2
 * under /soc, whose ranges are an identity map). */
u64 fdtReg(const void *fdt, int node, u32 index)
{
	int len;
	const fdt32_t *reg = (const fdt32_t *)fdt_getprop(fdt, node, "reg", &len);
	if (!reg || (u32)len < (index + 1) * 16)
		return 0;
	return (u64)fdt32_to_cpu(reg[index * 4]) << 32 |
	       fdt32_to_cpu(reg[index * 4 + 1]);
}

struct scan {
	void *fdt;
	const struct adt *adt;
	const struct adtNodeHdr *armIo;
	struct atcResult *r;
};

bool atcChild(const struct adtNodeHdr *a, void *ctx)
{
	struct scan *s = (struct scan *)ctx;
	const struct adtProp *name = adtGetProp(s->adt, a, "name");
	constexpr u32 prefixLen = sizeof("atc-phy") - 1;
	if (!name || name->length < prefixLen + 2 ||
	    memcmp(name->value, "atc-phy", prefixLen))
		return true;
	u8 digit = name->value[prefixLen];
	if (digit < '0' || digit > '1' || name->value[prefixLen + 1] != 0)
		return true;
	if (!compatHas(adtGetProp(s->adt, a, "compatible"), "atc-phy,t8103"))
		return true;

	u64 usb2 = adtRegPa(s->adt, a, s->armIo, 0);
	if (!usb2)
		return true;
	for (int n = fdt_node_offset_by_compatible(s->fdt, -1,
						   "apple,t8103-atcphy");
	     n >= 0; n = fdt_node_offset_by_compatible(s->fdt, n,
						       "apple,t8103-atcphy")) {
		if (fdtReg(s->fdt, n, 3) != usb2)
			continue;
		if (fillPhy(s->fdt, n, s->adt, a, (u32)(digit - '0'), *s->r))
			s->r->phys++;
		else
			dropProps(s->fdt, n);
		break;
	}
	return true;
}

} // namespace

struct atcResult dtSetAtcTunables(void *fdt, const struct adt *adt)
{
	struct atcResult r = { 0, 0, nullptr };
	const struct adtNodeHdr *armIo = adt ? adtFindByName(adt, "arm-io")
					     : nullptr;
	if (!armIo)
		return r;
	struct scan s = { fdt, adt, armIo, &r };
	adtForEachChild(adt, armIo, atcChild, &s);
	return r;
}
