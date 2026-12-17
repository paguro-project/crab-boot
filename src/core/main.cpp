// SPDX-License-Identifier: GPL-2.0
/*
 * crab-boot M0: take over from iBoot, show the boot screen and check what
 * iBoot handed over (bootArgs, CPU state, top of the ADT).
 *
 * With "-v" in the boot arguments (or a crabVerbose build) the boot screen
 * is replaced by a text console with the full dump, like macOS verbose boot.
 */

#include "adt.h"
#include "bootArgs.h"
#include "console.h"
#include "fb.h"
#include "hid.h"
#include "input.h"
#include "keymap.h"
#include "printf.h"
#include "string.h"
#include "sysreg.h"
#include "ui.h"
#include "wdt.h"
#include "xhci.h"

/* crabVersion, crabVerbose and crabTestPayloadMb come from CMake. */

/* iBoot does not tell the size of cmdline (see bootArgs.h): stop here. */
constexpr u32 cmdlineScanMax = 256;

constexpr u32 colorPanicBg = 0x5a1016;

extern char _start[], __stack_top[];

/* start.S: boot progress square at x = index * 64 px (see there). */
extern "C" void fbMark(u64 index, const struct bootArgs *ba);

/* Background of the boot screen (logo C array, see ui.cpp); the verbose
 * console uses it too so the logo blends in. */
extern const u32 logoBg;

static u64 gLoadBase;

/* Armed USB HID keyboard (boot protocol), pumped by pollInput below. */
struct kbdState {
	u8 slot; /* 0 while no keyboard is armed */
	u8 ep;
	u16 mps;
	u8 report[8];
	u32 dbgInterruptInCalls;
	u32 dbgInterruptInSuccess;
	u32 dbgReportsDecoded;
	u32 dbgScrollEvents;
};
static kbdState gKbd;
static Xhci *gUsb;
u32 gDbgCfgEpResult = 0;

/*
 * less-like scrolling: poll the keyboard for one report (decoding it into
 * the input ring) and apply arrow keys to the console viewport.
 *
 * Uses EP0 control transfer with HID Get Report request (class request 0x01)
 * instead of interrupt IN, because QEMU's xHCI doesn't complete interrupt IN
 * transfers for usb-kbd in the headless test.
 */
static void pollInput(void)
{
	if (gKbd.slot && gUsb) {
		gKbd.dbgInterruptInCalls++;
		/* HID Get Report: bmRequestType=0xA1 (Input|Interface|Class),
		 * bRequest=0x01 (Get Report), wValue=(type<<8)|reportId,
		 * wIndex=interface, wLength=report length.
		 * For boot keyboard: report type=1 (Input), report ID=1,
		 * interface=0, length=8. */
		const u8 setup[8] = {
			0xA1, 0x01,             /* Input, Get Report */
			0x01, 0x00,             /* report ID 1, type Input */
			0x00, 0x00,             /* interface 0 */
			0x08, 0x00              /* length 8 */
		};
		if (gUsb->controlTransfer(gKbd.slot, setup, gKbd.report,
					  sizeof(gKbd.report), true)) {
			gKbd.dbgInterruptInSuccess++;
			hidReportDefault(0, gKbd.report, sizeof(gKbd.report),
					  nullptr);
			gKbd.dbgReportsDecoded++;
		}
	}

	struct inputEvent e;
	while (InputQueue::pop(e)) {
		if (e.type != InputType::key || !e.state)
			continue;
		if (e.code == keymapUp || e.code == keymapDown)
			gKbd.dbgScrollEvents++;
		if (e.code == keymapUp)
			consoleScrollBy(-1);
		else if (e.code == keymapDown)
			consoleScrollBy(1);
	}
}

static void dumpBootArgs(const struct bootArgs *ba)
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

/* True if the boot arguments contain the space-separated word `arg`. */
static bool cmdlineHas(const struct bootArgs *ba, const char *arg)
{
	const char *c = ba->cmdline;
	u32 i = 0;

	while (i < cmdlineScanMax && c[i]) {
		while (i < cmdlineScanMax && c[i] == ' ')
			i++;
		u32 k = 0;
		while (arg[k] && i + k < cmdlineScanMax && c[i + k] == arg[k])
			k++;
		if (!arg[k] && (i + k >= cmdlineScanMax || c[i + k] == ' ' ||
				!c[i + k]))
			return true;
		while (i < cmdlineScanMax && c[i] && c[i] != ' ')
			i++;
	}
	return false;
}

static void dumpCpuState(u64 loadBase)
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
	const char *needle; /* substring of the node name or compatible */
	u64 reg;
	bool found;
};

static struct adtProbe gProbes[] = {
	{ "sio",           "sio",           0, false },
	{ "spi (spimc)",   "spimc",         0, false },
	{ "hid-transport", "hid-transport", 0, false },
	{ "dart-sio",      "dart-sio",      0, false },
	{ "dart-usb",      "dart-usb",      0, false },
	{ "usb-drd",       "usb-drd",       0, false },
	{ "atc-phy",       "atc-phy",       0, false },
	{ "nvme/ans",      "ans",           0, false },
	{ "nvme node",     "nvme",          0, false },
	{ "pci",           "pci",           0, false },
	{ "aic",           "aic",           0, false },
	{ "pmgr",          "pmgr",          0, false },
	{ "usb-c (tps)",   "tps6598",       0, false },
	{ "spmi/i2c",      "spmi",          0, false },
};

static void probeNode(const struct adt *adt, const struct adtNodeHdr *node,
		      const struct adtNodeHdr *parent)
{
	const struct adtProp *name = adtGetProp(adt, node, "name");
	const struct adtProp *compat = adtGetProp(adt, node, "compatible");

	for (u32 i = 0; i < arraySize(gProbes); i++) {
		if (gProbes[i].found)
			continue;
		bool hit = (name && blobContains(name->value, name->length,
						  gProbes[i].needle)) ||
			   (compat && blobContains(compat->value,
						    compat->length,
						    gProbes[i].needle));
		if (hit) {
			gProbes[i].found = true;
			gProbes[i].reg = adtRegPa(adt, node, parent, 0);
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

static void adtProbeSummary(void)
{
	printf("\nADT probes (input/storage plans):\n");
	for (u32 i = 0; i < arraySize(gProbes); i++) {
		printf("  %-14s ", gProbes[i].label);
		if (gProbes[i].found)
			printf("found");
		else
			printf("MISSING");
		if (gProbes[i].reg)
			printf("  reg 0x%llx", gProbes[i].reg);
		printf("\n");
	}
}

static void dumpAdt(const struct bootArgs *ba)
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
	adtProbeSummary();
}

#if crabTestPayloadMb > 0
/*
 * Size test (crabTestPayloadMb): the image ends with N MiB of a known
 * pattern (tools/mkpayload.py). Only the start symbol is referenced: the
 * end is beyond the reach of -mcmodel=tiny addressing.
 */
extern const u32 payloadTestStart[];

struct payloadResult {
	u64 start, end;     /* physical range of the payload */
	u64 badOffset;     /* first mismatch, valid if !ok */
	u32 got, want;
	bool ok;
};

static void payloadTest(struct payloadResult *r, bool showProgress)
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

static bool hidVerboseReport(u8 dev, const u8 *data, u32 len, void *ctx)
{
	(void)ctx;
	printf("report dev=0x%02x len=%u:", dev, len);
	for (u32 i = 0; i < len && i < 16; i++)
		printf(" %02x", data[i]);
	printf("\n");
	return hidReportDefault(dev, data, len, ctx);
}

/*
 * Phases P1/P2 first light (docs-untracked/INPUT-DRIVERS.md §4.4):
 * bring up the SPI HID transport and show what arrives, with a bounded
 * pump so a dead SIO cannot hang the boot.
 */
static void inputVerboseSession(const struct bootArgs *ba)
{
	struct adt adt;
	u64 pa = baKvaToPa(ba, ba->deviceTree);

	if (!adtInit(&adt, (const void *)(uintptrT)pa, ba->deviceTreeSize))
		return;

	printf("\ninput: SPI HID bring-up (dart-sio + sio)...\n");
	if (!hidStart(&adt)) {
		printf("input: transport unavailable "
		       "(dart-sio/sio missing, locked or no ack)\n");
		return;
	}

	u32 packets = hidPump(2000, hidVerboseReport, nullptr, 8);
	printf("input: %u CRC-valid packets\n", packets);

	printf("input: decoded events: ");
	struct inputEvent e;
	while (InputQueue::pop(e)) {
		if (e.type != InputType::key || !e.state)
			continue;
		u8 c = e.code;
		if (c >= 0x20 && c < 0x7f)
			printf("%c", c);
		else if (c == '\n')
			printf("<enter> ");
		else if (c == '\t')
			printf("<tab> ");
		else if (c == 0x1b)
			printf("<esc> ");
		else if (c == 0x08)
			printf("<bksp> ");
		else if (c)
			printf("<%02x> ", c);
	}
	printf("\n");
	InputQueue::reset();
}

/*
 * R1 first light (docs-untracked/USB-SUPPORT.md U1-U2): bring up the xHCI
 * host controller, report the port state and dump the descriptors of every
 * device found. Only a plain "xhci" node is accepted — that is what the
 * QEMU scenario provides. On real hardware the controller is a DWC3 behind
 * usb-drd, which needs pmgr power, ATC PHY init, host mode and a dart-usb
 * setup before any register access (VERBOSE-BOOT-FINDINGS.md §2); touching
 * it there aborts the bus, so it is only reported, never dereferenced.
 */
struct xhciFindCtx {
	const struct adt *adt;
	const struct adtNodeHdr **out; /* hit node, written once */
};

static bool xhciIsHit(const struct adt *adt, const struct adtNodeHdr *node)
{
	const struct adtProp *name = adtGetProp(adt, node, "name");
	const struct adtProp *compat = adtGetProp(adt, node, "compatible");

	return (name && blobContains(name->value, name->length, "xhci")) ||
	       (compat && blobContains(compat->value, compat->length, "xhci"));
}

static bool xhciHit(const struct adtNodeHdr *child, void *p)
{
	auto *c = static_cast<struct xhciFindCtx *>(p);

	if (xhciIsHit(c->adt, child)) {
		*c->out = child;
		return false;
	}
	struct xhciFindCtx sub = { c->adt, c->out };

	return adtForEachChild(c->adt, child, xhciHit, &sub);
}

/* Finds the plain xhci node; returns nullptr when there is none. */
static const struct adtNodeHdr *findXhciNode(const struct adt *adt)
{
	const struct adtNodeHdr *root = adtRoot(adt);

	if (xhciIsHit(adt, root))
		return root;
	const struct adtNodeHdr *hit = nullptr;
	struct xhciFindCtx c = { adt, &hit };

	adtForEachChild(adt, root, xhciHit, &c);
	return hit;
}

static void printHex(const u8 *v, u32 len)
{
	for (u32 i = 0; i < len; i++) {
		if (i && i % 16 == 0)
			printf("\n      ");
		printf("%02x ", v[i]);
	}
	printf("\n");
}

static const char *portSpeedName(u32 speed)
{
	switch (speed) {
	case 1: return "full-speed";
	case 2: return "low-speed";
	case 3: return "high-speed";
	case 4: return "super-speed";
	default: return "unknown";
	}
}

static void usbVerboseSession(const struct bootArgs *ba)
{
	struct adt adt;
	u64 pa = baKvaToPa(ba, ba->deviceTree);

	if (!adtInit(&adt, (const void *)(uintptrT)pa, ba->deviceTreeSize))
		return;

	printf("\nusb: xHCI bring-up...\n");
	const struct adtNodeHdr *xhciNode = findXhciNode(&adt);
	if (!xhciNode) {
		if (adtFindByCompat(&adt, "usb-drd"))
			printf("usb: usb-drd present, not supported yet "
			       "(needs pmgr power, ATC PHY, host mode, dart-usb)\n");
		else
			printf("usb: no xHCI node in the ADT\n");
		return;
	}
	u64 regs = adtRegPa(&adt, xhciNode, adtParent(&adt, xhciNode), 0);
	if (!regs) {
		printf("usb: xhci node has no reg\n");
		return;
	}

	static Xhci usb;
	if (!usb.init(regs)) {
		printf("usb: init failed\n");
		return;
	}
	gUsb = &usb;
	printf("usb: xHCI @ 0x%llx, %u ports, %u slots\n", regs, usb.maxPorts(),
	       usb.slotCount());

	static u8 cfgDesc[256];
	for (u32 p = 1; p <= usb.maxPorts(); p++) {
		usb.setPortPower(p);
		u32 sc = 0;
		for (u32 i = 0; i < 1000000; i++) {
			sc = usb.portStatus(p);
			if (sc & portCcs)
				break;
		}
		if (!(sc & portCcs)) {
			printf("usb: port %u: no device\n", p);
			continue;
		}
		printf("usb: port %u up, %s\n", p,
		       portSpeedName((sc & portSpeedMask) >> portSpeedShift));
		if (!usb.resetPort(p)) {
			printf("usb: port %u: reset failed\n", p);
			continue;
		}
		u8 slot = usb.addressDevice(p);
		if (!slot) {
			printf("usb: port %u: no slot for the device\n", p);
			continue;
		}

		/* Device descriptor (18 bytes). */
		u8 devDesc[18];
		const u8 getDev[8] = { 0x80, 6, 0x00, 0x01, 0, 0, 18, 0 };
		if (!usb.controlTransfer(slot, getDev, devDesc, 18, true)) {
			printf("usb: slot %u: GET_DESCRIPTOR(device) failed\n",
			       slot);
			continue;
		}
		printf("usb: slot %u: vid 0x%02x%02x pid 0x%02x%02x class 0x%02x\n",
		       slot, devDesc[9], devDesc[8], devDesc[11], devDesc[10],
		       devDesc[5]);
		printHex(devDesc, 18);

		/* Configuration descriptor: header first, then the whole thing. */
		u8 cfgHead[9];
		const u8 getCfgHead[8] = { 0x80, 6, 0x00, 0x02, 0, 0, 9, 0 };
		if (!usb.controlTransfer(slot, getCfgHead, cfgHead, 9, true)) {
			printf("usb: slot %u: GET_DESCRIPTOR(config) failed\n",
			       slot);
			continue;
		}
		u32 total = cfgHead[2] | (cfgHead[3] << 8);
		if (total > sizeof(cfgDesc))
			total = sizeof(cfgDesc);
		u8 getCfg[8] = { 0x80, 6, 0x00, 0x02, 0, 0, 0, 0 };
		getCfg[6] = (u8)(total & 0xff);
		getCfg[7] = (u8)(total >> 8);
		if (total > 9 &&
		    !usb.controlTransfer(slot, getCfg, cfgDesc, total, true)) {
			printf("usb: slot %u: config read failed\n", slot);
			continue;
		}
		if (total <= 9) {
			cfgDesc[0] = cfgHead[0];
			cfgDesc[1] = cfgHead[1];
			cfgDesc[2] = cfgHead[2];
			cfgDesc[3] = cfgHead[3];
			cfgDesc[4] = cfgHead[4];
			for (u32 i = 5; i < 9; i++)
				cfgDesc[i] = cfgHead[i];
			total = 9;
		}
		printf("usb: slot %u: config %u bytes, %u interfaces\n", slot,
		       total, cfgDesc[4]);
		printHex(cfgDesc, total);

		/* HID boot keyboard: an interface of class 3 (or carrying a
		 * HID class descriptor) with an interrupt IN endpoint; its
		 * 8-byte reports decode into the input ring (pollInput
		 * scrolls the console with the arrow keys). */
		bool inHid = false;
		for (u32 d = 0; d + 2 <= total;) {
			u32 len = cfgDesc[d];
			if (len < 2)
				break;
			if (cfgDesc[d + 1] == 4)
				inHid = cfgDesc[d + 4] == 0x03;
			else if (cfgDesc[d + 1] == 0x21)
				inHid = true; /* HID descriptor: same interface */
			else if (cfgDesc[d + 1] == 5 && inHid) {
				u8 addr = cfgDesc[d + 2];
				if ((addr & 0x80) && (cfgDesc[d + 3] & 3) == 3) {
					gKbd.slot = slot;
					gKbd.ep = addr & 0x7f;
					gKbd.mps =
						cfgDesc[d + 4] |
						(cfgDesc[d + 5] << 8);
					printf("usb: slot %u: HID keyboard on "
					       "ep %u, mps %u\n",
					       slot, gKbd.ep, gKbd.mps);
				}
			}
			d += len;
		}
	}
}

static void verboseBoot(const struct bootArgs *ba, u64 loadBase,
			 const struct wdtState *wdt)
{
	consoleSetLogo(true);
	consoleSetColors(0xffffff, logoBg);
	consoleInit();
	consoleClear();

	printf("crab-boot %s - M0 (verbose)\n", crabVersion);
	printf("============================\n\n");
	printf("arrow keys <up>/<down> scroll this text\n\n");
	dumpCpuState(loadBase);
	printf("\n");
	wdtPrint(wdt);
	printf("\n");
	dumpBootArgs(ba);
	printf("\n");
	dumpAdt(ba);
	/* USB before input: the SPI HID bring-up can fault on real hardware
	 * and would otherwise hide the xHCI section. */
	usbVerboseSession(ba);
	inputVerboseSession(ba);
#if crabTestPayloadMb > 0
	struct payloadResult r;
	printf("\npayload test: %u MiB ... ", crabTestPayloadMb);
	payloadTest(&r, false);
	if (r.ok)
		printf("OK, PA 0x%llx-0x%llx, topOfKernelData 0x%llx\n",
		       r.start, r.end, ba->topOfKernelData);
	else
		printf("FAILED at offset 0x%llx: got 0x%08x, want 0x%08x\n",
		       r.badOffset, r.got, r.want);
#endif
	printf("\nM0 done. <up>/<down> scroll; hold the power button to shut "
	       "down.\n");

	/* less-like: keep the dump on screen and let the arrows move it. */
	u64 freq = readSysreg(Sysreg::cntfrqEl0);
	for (;;) {
		pollInput();
		u64 until = readSysreg(Sysreg::cntpctEl0) + freq / 100;
		while (readSysreg(Sysreg::cntpctEl0) < until)
			;
	}
}

static void graphicalBoot(const struct bootArgs *ba)
{
	uiInit(crabVersion);
	uiStatus(20, "Watchdogs stopped");

	struct adt adt;
	u64 pa = baKvaToPa(ba, ba->deviceTree);
	if (!adtInit(&adt, (const void *)(uintptrT)pa, ba->deviceTreeSize)) {
		uiFail("Invalid device tree from iBoot");
		return;
	}

	const struct adtNodeHdr *root = adtRoot(&adt);
	const struct adtProp *model = adtGetProp(&adt, root, "model");
	uiStatus(50, "Device tree: %.*s, %u nodes at the root",
		  model ? (int)model->length : 1,
		  model ? (const char *)model->value : "?", root->nchildren);

	uiStatus(80, "Memory: %llu MiB", ba->memSize >> 20);

#if crabTestPayloadMb > 0
	struct payloadResult r;
	payloadTest(&r, true);
	if (!r.ok) {
		uiFail("Payload test FAILED at offset 0x%llx of %u MiB",
			r.badOffset, crabTestPayloadMb);
		uiFooter("got 0x%08x, want 0x%08x", r.got, r.want);
		return;
	}
	uiStatus(100, "Payload test OK: %u MiB loaded", crabTestPayloadMb);
	uiFooter("Image 0x%llx-0x%llx, topOfKernelData 0x%llx",
		  gLoadBase, r.end, ba->topOfKernelData);
	return;
#endif

	uiStatus(100, "Ready. Nothing to boot yet (M0)");
	uiFooter("Hold the power button to shut down. Add -v to boot-args for details.");
}

extern "C" void crabMain(const struct bootArgs *ba, u64 loadBase)
{
	gLoadBase = loadBase;
	fbMark(3, ba); /* checkpoint 3: in C++ */

	/* Stop the watchdogs first: anything slow below would get us reset. */
	struct wdtState wdt;
	wdtDisable(&wdt);
	fbMark(4, ba); /* checkpoint 4: watchdogs disabled */

	struct fbInfo fb = {
		.base = ba->video.base & ~3ull,
		.width = (u32)ba->video.width,
		.height = (u32)ba->video.height,
		.stride = (u32)ba->video.rowBytes,
		.bpp = (u32)(ba->video.depth & 0xff),
	};

	if (!fbInit(&fb)) {
		/* No framebuffer: a long row of squares means "unsupported". */
		for (u64 i = 5; i < 30; i++)
			fbMark(i, ba);
		halt();
	}

	if (crabVerbose || cmdlineHas(ba, "-v"))
		verboseBoot(ba, loadBase, &wdt);
	else
		graphicalBoot(ba);
}

/* Called from the exception vectors in start.S. */
struct excFrame {
	u64 x[31];
};

static const char *const excNames[] = {
	"sync (EL, SP0)",      "IRQ (EL, SP0)",      "FIQ (EL, SP0)",
	"SError (EL, SP0)",    "sync (EL, SPx)",     "IRQ (EL, SPx)",
	"FIQ (EL, SPx)",       "SError (EL, SPx)",   "sync (lower A64)",
	"IRQ (lower A64)",     "FIQ (lower A64)",    "SError (lower A64)",
	"sync (lower A32)",    "IRQ (lower A32)",    "FIQ (lower A32)",
	"SError (lower A32)",
};

extern "C" void crabException(u64 type, struct excFrame *f)
{
	u64 esr, elr, far, spsr;

	if (currentEl() == 2) {
		esr = readSysreg(Sysreg::esrEl2);
		elr = readSysreg(Sysreg::elrEl2);
		far = readSysreg(Sysreg::farEl2);
		spsr = readSysreg(Sysreg::spsrEl2);
	} else {
		esr = readSysreg(Sysreg::esrEl1);
		elr = readSysreg(Sysreg::elrEl1);
		far = readSysreg(Sysreg::farEl1);
		spsr = readSysreg(Sysreg::spsrEl1);
	}

	/* From the boot screen, switch to a full-screen text report. */
	if (!consoleReady() && fbReady()) {
		consoleSetColors(0xffffff, colorPanicBg);
		consoleInit();
		consoleClear();
		printf("crab-boot %s\n", crabVersion);
	}

	printf("\n*** EXCEPTION: %s ***\n",
	       type < arraySize(excNames) ? excNames[type] : "?");
	printf("ESR 0x%016llx (EC 0x%02llx)  ELR 0x%016llx\n", esr,
	       (esr >> 26) & 0x3f, elr);
	printf("FAR 0x%016llx  SPSR 0x%016llx\n", far, spsr);
	printf("ELR - load base = 0x%llx (llvm-addr2line -e build/crab-boot.elf)\n",
	       elr - gLoadBase);
	for (int i = 0; i < 31; i += 3) {
		for (int j = i; j < i + 3 && j < 31; j++)
			printf("x%-2d 0x%016llx  ", j, f->x[j]);
		printf("\n");
	}
	halt();
}
