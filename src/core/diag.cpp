// SPDX-License-Identifier: GPL-2.0
/*
 * Verbose boot dumps (diag.h): boot arguments, CPU state and the ADT,
 * and the payload size test.
 */
#include "diag.h"

#include "adt.h"
#include "bootArgs.h"
#include "printf.h"
#include "string.h"
#include "sysreg.h"
#if crabTestPayloadMb > 0
#include "ui.h"
#endif

extern char __stack_top[];

void dumpBootArgs(const struct bootArgs *ba)
{
	printf("bootArgs @ %p  revision %u  version %u\n", (const void *)ba,
	       ba->revision, ba->version);
	printf("  virtBase          0x%016llx\n", ba->virtBase);
	printf("  physBase          0x%016llx\n", ba->physBase);
	printf("  memSize           0x%016llx (%llu MiB)\n", ba->memSize,
	       ba->memSize >> 20);
	printf("  topOfKernelData 0x%016llx\n", ba->topOfKernelData);
	printf("  machineType       0x%08x\n", ba->machineType);
	printf("  deviceTree        0x%016llx (PA 0x%016llx), %u bytes\n",
	       ba->deviceTree, baKvaToPa(ba, ba->deviceTree),
	       ba->deviceTreeSize);
	printf("  video base 0x%016llx display %llu\n", ba->video.base,
	       ba->video.display);
	printf("        %llux%llu stride %llu depth 0x%llx\n", ba->video.width,
	       ba->video.height, ba->video.rowBytes, ba->video.depth);
	printf("  cmdline \"%.*s\"\n", 160, ba->cmdline);
}

void dumpCpuState(u64 loadBase)
{
	u32 el = currentEl();

	printf("cpu: EL%u  MIDR 0x%016llx  MPIDR 0x%016llx\n", el,
	       readSysreg(Sysreg::midrEl1), readSysreg(Sysreg::mpidrEl1));
	if (el == 2) {
		u64 sctlr = readSysreg(Sysreg::sctlrEl2);
		u64 hcr = readSysreg(Sysreg::hcrEl2);
		printf("     Sysreg::sctlrEl2 0x%016llx (M=%llu C=%llu I=%llu)\n", sctlr,
		       sctlr & 1, (sctlr >> 2) & 1, (sctlr >> 12) & 1);
		printf("     Sysreg::hcrEl2   0x%016llx (E2H=%llu TGE=%llu)\n", hcr,
		       (hcr >> 34) & 1, (hcr >> 27) & 1);
	} else {
		printf("     Sysreg::sctlrEl1 0x%016llx\n", readSysreg(Sysreg::sctlrEl1));
	}
	printf("     Sysreg::cntfrqEl0 %llu Hz  Sysreg::cntpctEl0 %llu\n",
	       readSysreg(Sysreg::cntfrqEl0), readSysreg(Sysreg::cntpctEl0));
	printf("image: loaded at 0x%016llx, stack top %p\n", loadBase,
	       (void *)__stack_top);
	if (loadBase & 0x7ff)
		printf("WARNING: load base not 2 KiB aligned, exception vectors "
		       "are misplaced\n");
}

static bool isPrintableString(const u8 *v, u32 len)
{
	/* A leading NUL is a number or a blob, not an empty string. */
	if (len < 2 || !v[0] || v[len - 1] != '\0')
		return false;
	for (u32 i = 0; i + 1 < len; i++)
		if (v[i] && (v[i] < 0x20 || v[i] > 0x7e))
			return false;
	return true;
}

/* Serial numbers end up in photos of the screen: do not show them. */
static bool isPrivateProp(const char *name)
{
	static const char needle[] = "serial";

	for (u32 i = 0; i + sizeof(needle) - 1 <= adtPropNameLen && name[i];
	     i++) {
		u32 k = 0;
		while (needle[k] && name[i + k] == needle[k])
			k++;
		if (!needle[k])
			return true;
	}
	return false;
}

static bool printProp(const struct adtProp *p, void *ctx)
{
	(void)ctx;
	printf("  %-24.*s %5u ", adtPropNameLen, p->name, p->length);
	if (isPrivateProp(p->name)) {
		printf("(hidden)\n");
	} else if (isPrintableString(p->value, p->length)) {
		/* Print NUL-separated string lists as "a", "b". */
		const char *v = (const char *)p->value;
		u32 off = 0, shown = 0;
		while (off + 1 < p->length && shown < 80) {
			const char *str = v + off;
			u32 len = 0;
			while (off + len < p->length && str[len])
				len++;
			if (!len)
				break; /* NUL padding after the last string */
			printf("%s\"%.*s\"", off ? ", " : "", (int)len, str);
			shown += len + 4;
			off += len + 1;
		}
		printf("\n");
	} else {
		u32 n = p->length < 16 ? p->length : 16;
		for (u32 i = 0; i < n; i++)
			printf("%02x", p->value[i]);
		printf("%s\n", p->length > n ? "..." : "");
	}
	return true;
}

/* Prints a NUL-terminated blob up to its first NUL. */
static void printNulStr(const u8 *v, u32 max)
{
	u32 n = 0;
	while (n + 1 < max && v[n])
		n++;
	printf("%.*s", (int)n, (const char *)v);
}

/* Prints a property as a comma-separated string list (device trees do). */
static void printStrList(const struct adtProp *p)
{
	if (!p)
		return;
	u32 off = 0;
	while (off < p->length && p->value[off]) {
		u32 len = 0;
		while (off + len < p->length && p->value[off + len])
			len++;
		printf("%s%.*s", off ? ", " : "", (int)len,
		       (const char *)(p->value + off));
		off += len + 1;
	}
}


/*
 * Nodes the input and storage plans care about (docs-untracked/
 * INPUT-DRIVERS.md §2 and §6, USB-SUPPORT.md §1 and §4). The summary at
 * the end of the tree answers their open questions on the last screen,
 * which is all that fits on the panel.
 */
struct adtProbe {
	const char *label;
	const char *match; /* exact node name, or a compatible substring */
	bool byCompat;
	u64 reg;
	bool found;
};

/* Node names and compatibles as the j313 ADT spells them. Names are
 * matched exactly: substrings hit unrelated nodes ("ans" is also in
 * "mapper-ans", "sio" in "dart-sio"). */
static struct adtProbe gProbes[] = {
	{ "sio",            "sio",           false, 0, false },
	{ "hid-transport",  "hid-transport", true,  0, false },
	{ "dart-sio",       "dart-sio",      false, 0, false },
	{ "gpio",           "gpio",          false, 0, false },
	{ "nub-gpio",       "nub-gpio",      false, 0, false },
	{ "usb-drd0",       "usb-drd0",      false, 0, false },
	{ "atc-phy0",       "atc-phy0",      false, 0, false },
	{ "dart-usb0",      "dart-usb0",     false, 0, false },
	{ "usb-c (cd3217)", "cd3217",        true,  0, false },
	{ "i2c0 (hpm bus)", "i2c0",          false, 0, false },
	{ "ans (nvme)",     "ans",           false, 0, false },
	{ "sart-ans",       "sart-ans",      false, 0, false },
	{ "apcie",          "apcie",         false, 0, false },
	{ "aic",            "aic",           false, 0, false },
	{ "pmgr",           "pmgr",          false, 0, false },
};

/* True if the NUL-terminated blob `p` equals `s`. */
static bool propIs(const struct adtProp *p, const char *s)
{
	u32 i = 0;
	while (i < p->length && s[i] && p->value[i] == (u8)s[i])
		i++;
	return !s[i] && (i == p->length || !p->value[i]);
}

static void probeNode(const struct adt *adt, const struct adtNodeHdr *node,
		      const struct adtNodeHdr *parent)
{
	const struct adtProp *name = adtGetProp(adt, node, "name");
	const struct adtProp *compat = adtGetProp(adt, node, "compatible");

	for (u32 i = 0; i < arraySize(gProbes); i++) {
		struct adtProbe &pr = gProbes[i];
		if (pr.found)
			continue;
		bool hit = pr.byCompat
			? compat && blobContains(compat->value, compat->length,
						 pr.match)
			: name && propIs(name, pr.match);
		if (hit) {
			pr.found = true;
			pr.reg = adtRegPa(adt, node, parent, 0);
		}
	}
}

static void dumpNode(const struct adt *adt, const struct adtNodeHdr *node,
		      const struct adtNodeHdr *parent, u32 depth);

struct dumpFrame {
	const struct adt *adt;
	const struct adtNodeHdr *node;
	u32 depth;
};

static bool dumpChildNode(const struct adtNodeHdr *node, void *ctx)
{
	struct dumpFrame *f = static_cast<struct dumpFrame *>(ctx);
	dumpNode(f->adt, node, f->node, f->depth + 1);
	return true;
}

static void dumpNode(const struct adt *adt, const struct adtNodeHdr *node,
		      const struct adtNodeHdr *parent, u32 depth)
{
	const struct adtProp *name = adtGetProp(adt, node, "name");
	const struct adtProp *compat = adtGetProp(adt, node, "compatible");
	const struct adtProp *reg = adtGetProp(adt, node, "reg");

	printf("%*s", (int)depth * 2, "");
	if (name)
		printNulStr(name->value, name->length);
	else
		printf("(root)");
	if (compat) {
		printf("  [");
		printStrList(compat);
		printf("]");
	}
	if (reg)
		printf("  reg 0x%llx", adtRegPa(adt, node, parent, 0));
	printf("\n");

	probeNode(adt, node, parent);

	struct dumpFrame f = { adt, node, depth };
	if (!adtForEachChild(adt, node, dumpChildNode, &f))
		printf("%*s<malformed child list>\n", (int)depth * 2, "");
}

static void adtProbeSummary(const struct adt *adt)
{
	printf("\nADT probes (input/storage plane):\n");
	for (u32 i = 0; i < arraySize(gProbes); i++) {
		printf("  %-16s %s", gProbes[i].label,
		       gProbes[i].found ? "found" : "MISSING");
		if (gProbes[i].reg)
			printf("  reg 0x%llx", gProbes[i].reg);
		printf("\n");
	}

	/* The SPI controller that carries the internal keyboard/trackpad
	 * is the hid-transport node's parent. */
	const struct adtNodeHdr *hid = adtFindByCompat(adt, "hid-transport");
	const struct adtNodeHdr *spi = hid ? adtParent(adt, hid) : nullptr;
	if (spi) {
		const struct adtProp *name = adtGetProp(adt, spi, "name");
		printf("  %-16s ", "hid spi host");
		if (name)
			printNulStr(name->value, name->length);
		printf("  reg 0x%llx\n",
		       adtRegPa(adt, spi, adtParent(adt, spi), 0));
	}
}

void dumpAdt(const struct bootArgs *ba)
{
	struct adt adt;
	u64 pa = baKvaToPa(ba, ba->deviceTree);

	if (!adtInit(&adt, (const void *)(uintptrT)pa, ba->deviceTreeSize)) {
		printf("ADT: invalid pointer/size\n");
		return;
	}

	const struct adtNodeHdr *root = adtRoot(&adt);
	printf("ADT root: %u properties, %u children\n", root->nprops,
	       root->nchildren);
	if (!adtForEachProp(&adt, root, printProp, nullptr))
		printf("ADT: malformed property list\n");

	printf("\nADT tree:\n");
	dumpNode(&adt, root, nullptr, 0);
	printf("\n");
	adtProbeSummary(&adt);
}

#if crabTestPayloadMb > 0
/*
 * Size test (crabTestPayloadMb): the image ends with N MiB of a known
 * pattern (tools/mkpayload.py). Only the start symbol is referenced: the
 * end is beyond the reach of -mcmodel=tiny addressing.
 */
extern const u32 payloadTestStart[];


void payloadTest(struct payloadResult *r, bool showProgress)
{
	const volatile u32 *p = payloadTestStart;
	u64 words = (u64)crabTestPayloadMb << 18;

	r->start = (u64)(uintptrT)p;
	r->end = r->start + words * 4;
	r->ok = true;
	for (u64 i = 0; i < words; i++) {
		u32 want = (u32)(i * 0x9E3779B1ull + 0x5A5A5A5Au);
		u32 got = p[i];
		if (got != want) {
			r->ok = false;
			r->badOffset = i * 4;
			r->got = got;
			r->want = want;
			return;
		}
		if (showProgress && !(i & ((4ull << 18) - 1)))
			uiStatus(85 + (u32)(i * 15 / words),
				  "Payload test: checking %llu of %u MiB",
				  i >> 18, crabTestPayloadMb);
	}
}
#endif
