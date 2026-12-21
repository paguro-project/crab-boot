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
#include "hpm.h"
#include "hid.h"
#include "input.h"
#include "keymap.h"
#include "printf.h"
#include "spiHid.h"
#include "trackpad.h"
#include "string.h"
#include "sysreg.h"
#include "ui.h"
#include "usbhost.h"
#include "wdt.h"
#include "xhci.h"

/* crabVersion, crabVerbose and crabTestPayloadMb come from CMake. */

/* Build tag printed with the version: git describe does not change
 * between uncommitted iterations, the tag does. Lets a photo of the panel
 * identify the running image (b17 = i2c + CD3217 USB-C controller woken
 * to S0 before the USB bring-up). */
static constexpr const char *crabBuildTag = "b23";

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

/* USB HID boot keyboard found by usbVerboseSession, pumped by pollInput. */
struct kbdState {
	u8 slot = 0; /* 0 while no keyboard is configured */
	s32 ep = -1; /* Xhci interrupt endpoint handle */
	alignas(64) u8 report[8] = {}; /* DMA target of the transfer */
};
static kbdState gKbd;

/* USB HID boot mouse, same arrangement. */
struct mouseState {
	s32 ep = -1;
	u8 len = 0;     /* bytes asked per report */
	u8 buttons = 0; /* last button bits */
	alignas(64) u8 report[8] = {};
};
static mouseState gMouse;
static Xhci *gUsb;

static bool hidVerboseReport(u8 dev, const u8 *data, u32 len, void *ctx);

/*
 * less-like scrolling: collect a keyboard report if one arrived (decoding
 * it into the input ring) and apply the arrow keys to the console. Nothing
 * is echoed: a line per report would grow the scrollback being scrolled
 * (and break the QEMU scroll-test's return-to-bottom check).
 */
/*
 * Typed keys go to the "keys:" line opened after "M0 done": printable
 * characters as themselves, Enter opens a new line, Backspace erases,
 * anything else as <usage> (HID usage, hex), so both keyboards can be
 * checked key by key.
 */
static void echoKey(const struct inputEvent &e)
{
	static u32 typed; /* characters on the current keys: line */
	if (e.code >= 0x20 && e.code < 0x7f) {
		printf("%c", e.code);
		typed++;
	} else if (e.code == keymapEnter) {
		printf("\nkeys: ");
		typed = 0;
	} else if (e.code == keymapBackspace) {
		if (typed) {
			printf("\b");
			typed--;
		}
	}
	else if (e.code == keymapTab)
		printf("<tab>");
	else if (e.code == keymapEsc)
		printf("<esc>");
	else
		printf("<%02x>", e.info);
	consoleFlush();
}

/* Hold-to-scroll timing, close to common keyboard typematic defaults. */
constexpr u64 scrollRepeatDelayMs = 300;
constexpr u64 scrollRepeatMs = 30;

/*
 * Two-finger scrolling: trackpad units of centroid travel per console
 * line. applespi.c's MacBook ranges span about 10000 units across the
 * pad, so this is roughly one line per 1.5 % of its height.
 */
constexpr s32 trackpadUnitsPerLine = 150;
static bool gTrackpad; /* multitouch mode acknowledged */

/*
 * One-finger pointer speed: trackpad units per pixel, halved for fast
 * strokes (a simple two-step acceleration) so slow moves stay precise
 * and a flick still crosses the panel. The first touch on hardware read
 * 1705,2596, so the pad spans several thousand units each way.
 */
constexpr s32 trackpadUnitsPerPx = 4;
constexpr s32 trackpadFastUnits = 60; /* per frame */

/* USB boot mouse: pixels per count (counts are about 1/400 inch). */
constexpr s32 mousePxPerCount = 2;
/* Console lines per wheel notch. */
constexpr s32 wheelLines = 3;

/* Pointer motion from the trackpad, with the sub-pixel remainder kept. */
static void trackpadPointer(const struct inputEvent &e)
{
	static s32 remX, remY;
	if (e.type != InputType::motion || e.code != 1) {
		remX = remY = 0;
		return;
	}
	s32 mag = (e.dx < 0 ? -e.dx : e.dx) + (e.dy < 0 ? -e.dy : e.dy);
	s32 gain = mag > trackpadFastUnits ? 2 : 1;
	remX += e.dx * gain;
	remY += e.dy * gain;
	s32 px = remX / trackpadUnitsPerPx, py = remY / trackpadUnitsPerPx;
	remX -= px * trackpadUnitsPerPx;
	remY -= py * trackpadUnitsPerPx;
	consolePointerMove(px, py);
}

/* Shows a click with the console cell under the pointer. */
static void echoClick(u8 button)
{
	static const char *const names[] = { "click", "right-click",
					     "middle-click" };
	const char *name = button >= 1 && button <= 3 ? names[button - 1]
						      : "button";
	u32 col, row;
	if (consolePointerCell(&col, &row))
		printf("<%s %u,%u>", name, col, row);
	else
		printf("<%s>", name);
	consoleFlush();
}

/*
 * USB boot mouse report (HID 1.11 B.2): buttons, then signed x and y
 * (+y down); byte 3 is the wheel when present (+ away from the user,
 * linux drivers/hid/usbhid/usbmouse.c REL_WHEEL), which scrolls toward
 * older lines like a wheel does everywhere.
 */
static void mouseReport(void)
{
	const u8 *r = gMouse.report;
	/* Verbose: the first raw reports on screen, to tell a device that
	 * stays silent from a decoder that drops the bytes. */
	static u8 dumped;
	if (dumped < 3) {
		dumped++;
		printf("mouse report (%u): %02x %02x %02x %02x %02x %02x "
		       "%02x %02x\n",
		       gMouse.len, r[0], r[1], r[2], r[3], r[4], r[5],
		       r[6], r[7]);
	}
	consolePointerMove((s8)r[1] * mousePxPerCount,
			   (s8)r[2] * mousePxPerCount);
	if (gMouse.len >= 4 && r[3])
		consoleScrollBy(-(s32)(s8)r[3] * wheelLines);
	u8 changed = (u8)(r[0] ^ gMouse.buttons);
	for (u8 b = 0; b < 3; b++)
		if ((changed >> b) & 1 && (r[0] >> b) & 1)
			echoClick((u8)(b + 1));
	gMouse.buttons = r[0];
	/* A shorter report must not replay the stale tail. */
	memset(gMouse.report, 0, sizeof(gMouse.report));
}

/*
 * Natural scrolling, as macOS defaults to: the text follows the fingers,
 * so moving them up (dy < 0) brings later lines into view.
 */
static void trackpadScroll(const struct inputEvent &e)
{
	static s32 acc;
	if (e.type != InputType::motion || e.code != 2) {
		acc = 0; /* a new gesture starts from rest */
		return;
	}
	acc -= e.dy;
	while (acc >= trackpadUnitsPerLine) {
		acc -= trackpadUnitsPerLine;
		consoleScrollBy(1);
	}
	while (acc <= -trackpadUnitsPerLine) {
		acc += trackpadUnitsPerLine;
		consoleScrollBy(-1);
	}
}

static void pollInput(void)
{
	if (gKbd.slot && gUsb &&
	    gUsb->pollInterruptIn(gKbd.ep, gKbd.report, sizeof(gKbd.report)))
		hidReportDefault(0, gKbd.report, sizeof(gKbd.report), nullptr);
	if (gMouse.ep >= 0 && gUsb &&
	    gUsb->pollInterruptIn(gMouse.ep, gMouse.report, gMouse.len))
		mouseReport();

	/* Internal keyboard/trackpad: one non-blocking pass, so
	 * reports land in the same input ring as the USB ones. Verbose: a raw
	 * packet on screen proves the transport even if the decoder is not. */
	if (spiHidUp())
		spiHidPoll(0, hidReportDefault, nullptr, 16);
	else if (hidUp())
		hidPump(0, hidVerboseReport, nullptr, 16);

	/*
	 * Typematic scrolling: a press scrolls one line at once; holding
	 * the arrow keeps scrolling after scrollRepeatDelayMs, one line every
	 * scrollRepeatMs, until its release. Neither keyboard repeats by
	 * itself (both only report changes; USB idle rate is 0), so the
	 * repeat is timed here.
	 */
	static s32 held;      /* -1 up, +1 down, 0 none */
	static u64 nextRepeat; /* timerMs of the next repeated line */
	struct inputEvent e;
	while (InputQueue::pop(e)) {
		if (e.type == InputType::motion || e.type == InputType::finger) {
			trackpadScroll(e);
			trackpadPointer(e);
			continue;
		}
		if (e.type == InputType::button) {
			if (e.state)
				echoClick(e.code);
			continue;
		}
		if (e.type != InputType::key)
			continue;
		s32 dir = e.code == keymapUp ? -1 : e.code == keymapDown ? 1 : 0;
		if (!dir) {
			if (e.state)
				echoKey(e);
			continue;
		}
		/* Arrows are not echoed: a line per press would grow the
		 * scrollback being scrolled through. */
		if (e.state) {
			held = dir;
			nextRepeat = timerMs() + scrollRepeatDelayMs;
			consoleScrollBy(dir);
		} else if (held == dir) {
			held = 0;
		}
	}
	if (held && timerMs() >= nextRepeat) {
		nextRepeat = timerMs() + scrollRepeatMs;
		consoleScrollBy(held);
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
	adtProbeSummary(&adt);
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
	/* Trackpad frames come at the scan rate: show only the first few. */
	static u32 trackpadShown;
	if (dev == trackpadDev && trackpadShown++ >= 3)
		return hidReportDefault(dev, data, len, ctx);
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

	/*
	 * Direct path first: the hid-transport device hangs off a CPU-side
	 * spimc controller (driven by PIO in mainline spi-apple.c), powered
	 * through its ADT enable pin. The SIO mailbox path stays as a
	 * fallback only.
	 */
	printf("\ninput: SPI HID bring-up (spi PIO + enable pin)...\n");
	consoleFlush(); /* the mode sweep waits on timeouts */
	const char *why = nullptr;
	u32 packets = 0;
	if (spiHidStart(&adt, &why)) {
		printf("\ninput: trackpad init (applespi info + multitouch)...\n");
		consoleFlush();
		gTrackpad = trackpadInit();
		packets = spiHidPoll(2000, hidVerboseReport, nullptr, 64);
	} else {
		printf("input: direct spi unavailable: %s\n", why);
		printf("\ninput: fallback, SIO mailbox bring-up...\n");
		consoleFlush();
		if (!hidStart(&adt, &why)) {
			printf("input: transport unavailable: %s\n", why);
			hidDumpRings();
			return;
		}
		packets = hidPump(2000, hidVerboseReport, nullptr, 8);
		if (!packets)
			hidDumpRings();
	}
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
 * device found. A plain "xhci" node is used directly (the QEMU scenario);
 * on real hardware the controller is a DWC3 behind usb-drd, which
 * usbHostBringUp() powers, resets into host mode and exposes as the xHCI
 * register window (USB-SUPPORT.md §5).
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

static void usbDelayMs(u32 ms)
{
	u64 end = timerMs() + ms;
	while (timerMs() < end)
		;
}

/* Hub class requests (USB 2.0 11.24.2): port features and status. */
constexpr u8 hubFeatPortReset = 4;
constexpr u8 hubFeatPortPower = 8;
constexpr u8 hubFeatCPortConnection = 16;
constexpr u8 hubFeatCPortReset = 20;
constexpr u16 hubPortConnection = 1u << 0;  /* wPortStatus */
constexpr u16 hubPortEnable = 1u << 1;
constexpr u16 hubPortLowSpeed = 1u << 9;
constexpr u16 hubPortHighSpeed = 1u << 10;
constexpr u16 hubChangeReset = 1u << 4;     /* wPortChange */
/* Hub tiers crab-boot follows below a root port (route string allows 5). */
constexpr u32 usbMaxHubDepth = 2;

static bool hubPortFeature(Xhci &usb, u8 slot, bool set, u8 feat, u8 port)
{
	const u8 req[8] = { 0x23, (u8)(set ? 3 : 1), feat, 0, port, 0, 0, 0 };
	return usb.controlTransfer(slot, req, nullptr, 0, false);
}

static bool hubPortStatus(Xhci &usb, u8 slot, u8 port, u16 *status,
			  u16 *change)
{
	alignas(8) static u8 st[4];
	const u8 req[8] = { 0xa3, 0, 0, 0, port, 0, 4, 0 };
	if (!usb.controlTransfer(slot, req, st, 4, true))
		return false;
	*status = (u16)(st[0] | (st[1] << 8));
	*change = (u16)(st[2] | (st[3] << 8));
	return true;
}

static void usbEnumerate(Xhci &usb, const struct usbAttach &at, u32 depth);

/*
 * Hub (USB 2.0 chapter 11): read the hub descriptor, tell the xHC the
 * slot is a hub, power every downstream port, then reset and enumerate
 * each connected one. A high-speed hub's transaction translator carries
 * low/full-speed children, so their slot context names it (xHCI 6.2.2).
 * Multi-TT hubs run in their default single-TT setting (alternate
 * setting 0), so MTT stays off.
 */
static void usbHub(Xhci &usb, u8 slot, const struct usbAttach &at,
		   u32 depth)
{
	alignas(8) static u8 hd[16];
	const u8 getHub[8] = { 0xa0, 6, 0, 0x29, 0, 0, sizeof(hd), 0 };
	if (!usb.controlTransfer(slot, getHub, hd, sizeof(hd), true) ||
	    hd[1] != 0x29) {
		printf("usb: hub slot %u: no hub descriptor\n", slot);
		return;
	}
	u8 ports = hd[2];
	u16 chars = (u16)(hd[3] | (hd[4] << 8));
	u8 ttThink = (u8)((chars >> 5) & 3);
	u32 pwrGoodMs = hd[5] * 2u;
	printf("usb: hub slot %u: %u ports, power-good %u ms, tt think %u\n",
	       slot, ports, pwrGoodMs, ttThink);
	if (ports > 15)
		ports = 15; /* one route-string nibble per tier */

	if (!usb.configureHub(slot, ports, false, ttThink))
		printf("usb: hub slot %u: xHC hub setup failed\n", slot);

	for (u8 p = 1; p <= ports; p++)
		hubPortFeature(usb, slot, true, hubFeatPortPower, p);
	usbDelayMs(pwrGoodMs);

	/* A device behind a bus-powered hub needs its own power-up before
	 * it pulls D+/D- up: poll up to 2 s for any connect, then the
	 * 100 ms connect debounce (USB 2.0 7.1.7.3). */
	u64 until = timerMs() + 2000;
	bool any = false;
	while (!any && timerMs() < until) {
		for (u8 p = 1; p <= ports && !any; p++) {
			u16 st = 0, ch = 0;
			any = hubPortStatus(usb, slot, p, &st, &ch) &&
			      (st & hubPortConnection);
		}
		if (!any)
			usbDelayMs(20);
	}
	usbDelayMs(100);

	bool hubHigh = usb.slotSpeed(slot) == speedHigh;
	for (u8 p = 1; p <= ports; p++) {
		u16 st = 0, ch = 0;
		if (!hubPortStatus(usb, slot, p, &st, &ch)) {
			printf("usb: hub slot %u port %u: status failed\n",
			       slot, p);
			continue;
		}
		if (!(st & hubPortConnection)) {
			/* wPortStatus bit 8 = port power (USB 2.0 11.24.2.7). */
			printf("usb: hub slot %u port %u: empty (status 0x%04x "
			       "change 0x%04x)\n",
			       slot, p, st, ch);
			continue;
		}

		hubPortFeature(usb, slot, true, hubFeatPortReset, p);
		u64 end = timerMs() + 500;
		while (hubPortStatus(usb, slot, p, &st, &ch) &&
		       !(ch & hubChangeReset) && timerMs() < end)
			;
		hubPortFeature(usb, slot, false, hubFeatCPortReset, p);
		hubPortFeature(usb, slot, false, hubFeatCPortConnection, p);
		if (!(st & hubPortEnable)) {
			printf("usb: hub slot %u port %u: reset failed "
			       "(status 0x%04x)\n", slot, p, st);
			continue;
		}
		usbDelayMs(10); /* reset recovery, USB 2.0 7.1.7.5 */

		u32 speed = (st & hubPortLowSpeed)    ? speedLow
			    : (st & hubPortHighSpeed) ? speedHigh
						      : speedFull;
		printf("usb: hub slot %u port %u: %s device\n", slot, p,
		       portSpeedName(speed));

		struct usbAttach child = at;
		child.speed = speed;
		child.route = at.route | ((u32)p << (4 * depth));
		if (hubHigh && speed != speedHigh) {
			child.ttSlot = slot;
			child.ttPort = p;
		}
		usbEnumerate(usb, child, depth + 1);
	}
}

/*
 * Address one device, read its descriptors, and either configure a HID
 * boot keyboard or, for a hub, enumerate what hangs below it.
 */
static void usbEnumerate(Xhci &usb, const struct usbAttach &at, u32 depth)
{
	alignas(8) static u8 cfgDesc[256];
	alignas(8) static u8 devDesc[18];

	u8 slot = usb.addressDevice(at);
	if (!slot) {
		printf("usb: port %u route 0x%x: no slot for the device\n",
		       at.rootPort, at.route);
		return;
	}

	/* Low/full speed: EP0 starts at 8 bytes; read bMaxPacketSize0
	 * first and widen it (USB 2.0 9.6.1, 5.5.3). */
	u32 speed = usb.slotSpeed(slot);
	if (speed == speedLow || speed == speedFull) {
		const u8 getDev8[8] = { 0x80, 6, 0x00, 0x01, 0, 0, 8, 0 };
		if (usb.controlTransfer(slot, getDev8, devDesc, 8, true) &&
		    devDesc[7] > 8 && !usb.setEp0Mps(slot, devDesc[7]))
			printf("usb: slot %u: EP0 mps %u not taken\n", slot,
			       devDesc[7]);
	}

	/* Device descriptor (18 bytes). */
	const u8 getDev[8] = { 0x80, 6, 0x00, 0x01, 0, 0, 18, 0 };
	if (!usb.controlTransfer(slot, getDev, devDesc, 18, true)) {
		printf("usb: slot %u: GET_DESCRIPTOR(device) failed\n", slot);
		return;
	}
	printf("usb: slot %u: vid 0x%02x%02x pid 0x%02x%02x class 0x%02x\n",
	       slot, devDesc[9], devDesc[8], devDesc[11], devDesc[10],
	       devDesc[4]);
	printHex(devDesc, 18);

	/* Configuration descriptor: header first, then the whole thing. */
	const u8 getCfgHead[8] = { 0x80, 6, 0x00, 0x02, 0, 0, 9, 0 };
	if (!usb.controlTransfer(slot, getCfgHead, cfgDesc, 9, true)) {
		printf("usb: slot %u: GET_DESCRIPTOR(config) failed\n", slot);
		return;
	}
	u32 total = cfgDesc[2] | (cfgDesc[3] << 8);
	if (total > sizeof(cfgDesc))
		total = sizeof(cfgDesc);
	if (total < 9)
		total = 9;
	u8 getCfg[8] = { 0x80, 6, 0x00, 0x02, 0, 0, 0, 0 };
	getCfg[6] = (u8)(total & 0xff);
	getCfg[7] = (u8)(total >> 8);
	if (total > 9 &&
	    !usb.controlTransfer(slot, getCfg, cfgDesc, total, true)) {
		printf("usb: slot %u: config read failed\n", slot);
		return;
	}
	printf("usb: slot %u: config %u bytes, %u interfaces\n", slot, total,
	       cfgDesc[4]);
	printHex(cfgDesc, total);

	/* Hub: device class 9 (USB 2.0 11.23.1). Configure, then walk it. */
	if (devDesc[4] == 0x09) {
		const u8 setConfig[8] = { 0x00, 9, cfgDesc[5], 0, 0, 0, 0, 0 };
		if (!usb.controlTransfer(slot, setConfig, nullptr, 0, false)) {
			printf("usb: slot %u: SET_CONFIGURATION failed\n",
			       slot);
			return;
		}
		if (depth >= usbMaxHubDepth) {
			printf("usb: slot %u: hub too deep, skipped\n", slot);
			return;
		}
		usbHub(usb, slot, at, depth);
		return;
	}

	/*
	 * HID boot devices (HID 1.11 4.2, 4.3): interface class 3, subclass
	 * 1 (boot), protocol 1 (keyboard) or 2 (mouse), each with an
	 * interrupt IN endpoint. One device may carry both (keyboards with
	 * a pointing interface).
	 */
	struct bootIface {
		u8 iface = 0xff;
		u8 ep = 0;
		u8 interval = 0;
		u16 mps = 0;
	};
	struct bootIface found[3]; /* indexed by the boot protocol */
	u8 curProto = 0;
	for (u32 d = 0; d + 2 <= total;) {
		u32 len = cfgDesc[d];
		if (len < 2 || d + len > total)
			break;
		if (cfgDesc[d + 1] == 4 && len >= 9) {
			bool boot = cfgDesc[d + 5] == 0x03 &&
				    cfgDesc[d + 6] == 0x01;
			u8 proto = cfgDesc[d + 7];
			curProto = boot && (proto == 1 || proto == 2) &&
					   found[proto].iface == 0xff
				? proto : 0;
			if (curProto)
				found[curProto].iface = cfgDesc[d + 2];
		} else if (cfgDesc[d + 1] == 5 && len >= 7 && curProto &&
			   !found[curProto].ep) {
			u8 addr = cfgDesc[d + 2];
			if ((addr & 0x80) && (cfgDesc[d + 3] & 3) == 3) {
				struct bootIface &f = found[curProto];
				f.ep = addr & 0x0f;
				f.mps = (u16)(cfgDesc[d + 4] |
					      (cfgDesc[d + 5] << 8)) & 0x7ff;
				f.interval = cfgDesc[d + 6];
			}
		}
		d += len;
	}

	/* The xHC learns about the endpoints first (Configure Endpoint),
	 * then the device is put in the Configured state (USB 2.0
	 * 9.4.7); interrupt endpoints stay unusable before that. */
	const struct bootIface &k = found[1];
	const struct bootIface &m = found[2];
	s32 kbdEp = k.ep && gKbd.ep < 0
		? usb.configureInterruptIn(slot, k.ep, k.mps, k.interval) : -1;
	s32 mouseEp = m.ep && gMouse.ep < 0
		? usb.configureInterruptIn(slot, m.ep, m.mps, m.interval) : -1;
	const u8 setConfig[8] = { 0x00, 9, cfgDesc[5], 0, 0, 0, 0, 0 };
	if (!usb.controlTransfer(slot, setConfig, nullptr, 0, false)) {
		printf("usb: slot %u: SET_CONFIGURATION failed\n", slot);
		return;
	}

	/* Boot protocol, so reports have the fixed layouts of HID 1.11
	 * appendix B, and idle 0: report only on change (7.2.4, 7.2.5). */
	auto bootProtocol = [&](u8 iface) {
		const u8 setProtocol[8] = { 0x21, 0x0b, 0, 0, iface, 0, 0, 0 };
		const u8 setIdle[8] = { 0x21, 0x0a, 0, 0, iface, 0, 0, 0 };
		if (!usb.controlTransfer(slot, setProtocol, nullptr, 0, false))
			printf("usb: slot %u: SET_PROTOCOL(boot) failed\n",
			       slot);
		usb.controlTransfer(slot, setIdle, nullptr, 0, false);
	};
	if (kbdEp >= 0) {
		bootProtocol(k.iface);
		gKbd.slot = slot;
		gKbd.ep = kbdEp;
		printf("usb: slot %u: HID boot keyboard, ep %u IN, mps %u, "
		       "interval %u\n", slot, k.ep, k.mps, k.interval);
	}
	if (mouseEp >= 0) {
		bootProtocol(m.iface);
		gMouse.ep = mouseEp;
		/* Buttons, x, y (B.2) plus the wheel byte many mice keep in
		 * boot mode (linux drivers/hid/usbhid/usbmouse.c reads
		 * data[3]); never more than the endpoint's packet. */
		gMouse.len = (u8)(m.mps < sizeof(gMouse.report)
					  ? m.mps : sizeof(gMouse.report));
		printf("usb: slot %u: HID boot mouse, ep %u IN, mps %u, "
		       "interval %u\n", slot, m.ep, m.mps, m.interval);
	}
}

static void usbVerboseSession(const struct bootArgs *ba)
{
	struct adt adt;
	u64 pa = baKvaToPa(ba, ba->deviceTree);

	if (!adtInit(&adt, (const void *)(uintptrT)pa, ba->deviceTreeSize))
		return;

	printf("\nusb: xHCI bring-up...\n");
	consoleFlush(); /* port polling and transfers wait */
	const struct adtNodeHdr *xhciNode = findXhciNode(&adt);
	u64 regs = 0;
	if (xhciNode) {
		regs = adtRegPa(&adt, xhciNode, adtParent(&adt, xhciNode), 0);
		if (!regs) {
			printf("usb: xhci node has no reg\n");
			return;
		}
	} else if (adtFindByCompat(&adt, "usb-drd")) {
		/* The USB-C port controller first: asleep, it gives the
		 * port no VBUS and a bus-powered hub never connects (b16:
		 * PORTSC pp 1, pls 5, no CCS on both ports). */
		u32 hpms = hpmPowerUp(&adt);
		printf("usb: %u usb-c controller(s) in S0\n", hpms);
		UsbHost r = usbHostBringUp(&adt, &regs);
		if (r != UsbHost::ok) {
			printf("usb: dwc3 bring-up failed: %s\n",
			       usbHostName(r));
			return;
		}
		printf("usb: dwc3 in host mode, xHCI window 0x%llx\n", regs);
	} else {
		printf("usb: no xHCI node in the ADT\n");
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

	for (u32 p = 1; p <= usb.maxPorts(); p++) {
		usb.setPortPower(p);
		/* Up to 1 s for a connect: a bus-powered hub needs VBUS, its
		 * own power-up and the 100 ms connect debounce first. */
		u32 sc = 0;
		u64 end = timerMs() + 1000;
		do {
			sc = usb.portStatus(p);
		} while (!(sc & portCcs) && timerMs() < end);
		if (!(sc & portCcs)) {
			/* PORTSC fields (xHCI 5.4.8): PP bit 9, PLS bits 8:5 (5 =
			 * RxDetect, 4 = Disabled), CCS bit 0. Without a connect,
			 * PP set says the controller drives power; VBUS itself
			 * comes from the USB-C port controller. */
			printf("usb: port %u: no device (portsc 0x%08x: pp %u "
			       "pls %u)\n",
			       p, sc, (sc >> 9) & 1, (sc >> 5) & 0xf);
			continue;
		}
		/* USB 2.0 speed is only known after the reset: high-speed
		 * devices chirp during it (USB 2.0 7.1.7.5). */
		if (!usb.resetPort(p)) {
			printf("usb: port %u: reset failed\n", p);
			continue;
		}
		sc = usb.portStatus(p);
		printf("usb: port %u up, %s\n", p,
		       portSpeedName((sc & portSpeedMask) >> portSpeedShift));
		struct usbAttach at;
		at.rootPort = p;
		usbEnumerate(usb, at, 0);
	}
}

static void verboseBoot(const struct bootArgs *ba, u64 loadBase,
			 const struct wdtState *wdt)
{
	consoleSetLogo(true);
	consoleSetColors(0xffffff, logoBg);
	consoleInit();
	consoleClear();

	printf("crab-boot %s %s - M0 (verbose)\n", crabVersion, crabBuildTag);
	printf("============================\n\n");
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
	printf("\nM0 done. %s%shold the power button to shut down.\n",
	       (gKbd.slot || hidUp() || spiHidUp()) ? "<up>/<down> scroll; " : "",
	       gTrackpad ? "trackpad: one finger moves the pointer, two "
			   "scroll; " : "");
	if (gMouse.ep >= 0)
		printf("USB mouse: moves the pointer, wheel scrolls.\n");
	printf("keys: ");
	consolePointerShow(gTrackpad || gMouse.ep >= 0);

	consoleFlush();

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
	consoleFlush();
	halt();
}
