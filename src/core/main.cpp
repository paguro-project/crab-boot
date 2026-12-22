// SPDX-License-Identifier: GPL-2.0
/*
 * crab-boot: take over from iBoot, bring the machine up in stages, list
 * the systems found and start the chosen kernel.
 *
 * The stages (gSteps) are the same whatever draws the screen. A Qt build
 * draws everything in QML (src/qt, docs/QT.md) and has no other screens:
 * everything printed goes to the boot log (bootLog.h), which the QML
 * screens show on demand ("Log"; open from the start with "-v"). The
 * built-in build draws its own boot screen and menu (ui.h, menu.h); with
 * "-v" in the boot arguments (or a crabVerbose build) it shows a text
 * console with the full dump instead, like macOS verbose boot
 * (verbose.h).
 */

#include "adt.h"
#include "bootArgs.h"
#include "bootStep.h"
#include "crumb.h"
#include "diag.h"
#include "drive.h"
#include "entries.h"
#include "fb.h"
#include "inputs.h"
#include "linux.h"
#include "macos.h"
#include "notice.h"
#include "power.h"
#include "printf.h"
#include "progress.h"
#include "string.h"
#include "sysreg.h"
#include "usbBus.h"
#include "wdt.h"
#if crabQt
#include "qtFrontend.h"
#include "qtRuntime.h"
#else
#include "console.h"
#include "menu.h"
#include "ui.h"
#include "verbose.h"
#endif

/* crabVersion, crabVerbose and crabTestPayloadMb come from CMake. */

/* Build tag printed with the version: git describe does not change
 * between uncommitted iterations, the tag does. Lets a photo of the panel
 * identify the running image (b17 = i2c + CD3217 USB-C controller woken
 * to S0 before the USB bring-up). */
static constexpr const char *crabBuildTag = "b42";

/* iBoot does not tell the size of cmdline (see bootArgs.h): stop here. */
constexpr u32 cmdlineScanMax = 256;

constexpr u32 colorPanicBg = 0x5a1016;

extern char _end[];

/* start.S: boot progress square at x = index * 64 px (see there). */
extern "C" void fbMark(u64 index, const struct bootArgs *ba);

static u64 gLoadBase;
static const struct bootArgs *gBootArgs;
static char gVersion[64]; /* "<crabVersion> <crabBuildTag>" */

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

/* ---- the systems on the drive ------------------------------------- */

/* "crab-menu-demo" in the boot arguments: fake kernels (QEMU tests). */
static bool gMenuDemo;
/* The last scan: what the menu lists. */
static struct bootScan gScan;

static void menuScan(struct bootScan &out)
{
	struct driveView view;
	usbBusRescan();
	bool drive = driveView(view);
	/* The internal SSD and the NVRAM are read once: R only looks at
	 * the external drive again. */
	struct macosView mac = {};
	if (!gMenuDemo) {
		macosScan(gBootArgs);
		for (u32 i = 0; i < macosCount() && i < 4; i++)
			mac.names[mac.count++] = macosGet(i)->name;
		mac.note = macosNote();
	}
	bootScanRun(out, gMenuDemo, drive ? &view : nullptr, usbBusReason(),
		    usbBusTree(), &mac);
}

/* ---- macOS and power ------------------------------------------------ */

static bool gMacosPending; /* alt-boot-volume written: restart */

/* Asks iBoot to start macOS install `ref` once; false after saying why
 * with menuNotice. */
static bool macosChoose(u32 ref)
{
	const struct macosTarget *t = macosGet(ref);
	if (!t) {
		menuNotice(true, "This macOS entry is not available.", "");
		return false;
	}
	if (const char *why = macosBootNext(ref)) {
		menuNotice(true, "macOS cannot be chosen from here.", why);
		return false;
	}
	char l1[96];
	snprintf(l1, sizeof(l1), "Restarting into %s", t->name);
	menuNotice(false, l1, "This choice lasts one boot.");
	gMacosPending = true;
	return true;
}

[[noreturn]] static void restartNow(void)
{
	usbBusShutdown();
	const char *why = powerRestart(gBootArgs);
	printf("power: restart failed: %s\n", why ? why : "?");
	halt();
}

#if crabQt
/* Null never comes back: the machine is off. */
static const char *systemPowerOff(void)
{
	return powerOff(gBootArgs);
}
#endif

/* ---- starting a kernel -------------------------------------------- */

static struct linuxLayout gKernel; /* the loaded one */
static const char *gBootTitle;

/* Loading progress, about every 4 MiB. */
static void bootStatus(const char *what, u32 done, u32 total)
{
	progressReport(done, total, "%s: %u of %u KiB", what, done >> 10,
		       total >> 10);
}

/* RAM still in use while a kernel loads: the Qt runtime's arena. */
static u64 loadEnd(void)
{
#if crabQt
	return qtRuntimeArenaBase();
#else
	return 0;
#endif
}

/*
 * E5: reads kernel `ref` of the last scan, its device tree and initrd
 * from the drive (read-only) into their place in RAM. Returns false
 * after saying why with menuNotice.
 */
static bool kernelLoad(u32 ref)
{
	if (gMenuDemo || ref >= driveKernelCount()) {
		menuNotice(true, "This is a demo entry.",
			   "Only kernels found on the drive can start.");
		return false;
	}
	gBootTitle = driveKernelTitle(ref);
	if (!driveLoadKernel(gBootArgs, ref, (u64)(uintptrT)_end, loadEnd(),
			     gKernel, bootStatus))
		return false;

	char l1[96], l2[96];
	if (linuxNote()[0])
		snprintf(l1, sizeof(l1), "Starting %s (%s)", gBootTitle,
			 linuxNote());
	else
		snprintf(l1, sizeof(l1), "Starting %s", gBootTitle);
	printf("e5: %s\n", linuxNote());
	snprintf(l2, sizeof(l2), "%s", linuxBootArgs());
	menuNotice(false, l1, l2);
	return true;
}

/* Enters the loaded kernel. Nothing of crab-boot may run or DMA once
 * Linux owns the RAM. */
[[noreturn]] static void kernelStart(void)
{
	usbBusShutdown();
	linuxStart(gKernel);
}

/* ---- the stages of the boot --------------------------------------- */

static const char *stepDeviceTree(const struct bootArgs *ba)
{
	struct adt adt;
	u64 pa = baKvaToPa(ba, ba->deviceTree);
	if (!adtInit(&adt, (const void *)(uintptrT)pa, ba->deviceTreeSize))
		return "Invalid device tree from iBoot";
	const struct adtNodeHdr *root = adtRoot(&adt);
	const struct adtProp *model = adtGetProp(&adt, root, "model");
	progressReport(0, 0, "%.*s, %llu MiB of memory",
		       model ? (int)model->length : 1,
		       model ? (const char *)model->value : "?",
		       ba->memSize >> 20);
	return nullptr;
}

/* USB and input problems do not stop the boot: the menu says what is
 * missing (no drive, no keyboard) and R looks again. */
static const char *stepUsb(const struct bootArgs *ba)
{
	usbBusBringUp(ba);
	return nullptr;
}

static const char *stepInput(const struct bootArgs *ba)
{
	inputsBringUp(ba);
	return nullptr;
}

static const char *stepScan(const struct bootArgs *ba)
{
	(void)ba;
	menuScan(gScan);
	return nullptr;
}

static const struct bootStep gSteps[] = {
	{ "Reading the device tree", 50, stepDeviceTree },
	{ "Starting USB", 85, stepUsb },
	{ "Starting the keyboard and trackpad", 95, stepInput },
	{ "Looking for systems", 100, stepScan },
};

/* ---- front ends ---------------------------------------------------- */

/* What iBoot handed over, at the top of the boot log. */
static void logHeader(const struct bootArgs *ba, const struct wdtState *wdt)
{
	printf("crab-boot %s\n\n", gVersion);
	dumpCpuState(gLoadBase);
	printf("\n");
	wdtPrint(wdt);
	printf("\n");
	dumpBootArgs(ba);
}

#if crabQt
static void qtStart(void)
{
	if (gMacosPending)
		restartNow();
	kernelStart();
}

static const struct qtFrontendHooks gQtHooks = {
	inputsPump,  menuScan, inputsPointer,  kernelLoad,
	macosChoose, qtStart,  systemPowerOff,
};

/* Nothing can be drawn without Qt: the panel turns red, the boot log and
 * the UART (if any) say why. */
[[noreturn]] static void fatal(const char *why)
{
	printf("\n*** %s ***\n", why);
	fbFill(0, 0, fbWidth(), fbHeight(), fbColor(colorPanicBg));
	halt();
}

/* The whole boot in QML: the stages, the menu, the kernel loading. Comes
 * back only if Qt cannot run here. */
[[noreturn]] static void qtBoot(const struct bootArgs *ba,
				  const struct wdtState *wdt, bool showLog)
{
	/* QEMU virt's PL011 (tests/qemu/run.py): the log on the serial port. */
	if (cmdlineHas(ba, "crab-uart-qemu"))
		qtRuntimeSetUart(0x09000000);
	logHeader(ba, wdt);
	qtFrontendRun(ba, gVersion, gSteps, arraySize(gSteps), gScan, gQtHooks,
		      showLog);
	fatal("Qt could not start (see the log above)");
}
#else
/* Built-in menu: a kernel's loading progress in its notice area. */
static void loadNotice(u32 done, u32 total, const char *detail)
{
	(void)done;
	(void)total;
	char l1[96];
	snprintf(l1, sizeof(l1), "Loading %s", gBootTitle);
	menuNotice(false, l1, detail);
}

static void menuBoot(u32 ref)
{
	progressSetSink(loadNotice);
	bool ok = kernelLoad(ref);
	progressSetSink(nullptr);
	if (ok)
		kernelStart();
}

static void menuMacos(u32 ref)
{
	if (macosChoose(ref) && gMacosPending)
		restartNow();
}

static const struct menuHooks gMenuHooks = { inputsPump, menuScan, menuBoot,
					     menuMacos };

/* Verbose console, Tab: the stages ran there; scan and open the menu. */
static void openMenu(const struct bootArgs *ba)
{
	(void)ba;
	consoleRelease();
	menuScan(gScan);
	menuRun(gVersion, gMenuHooks, inputsPointer(), &gScan);
}

/* The built-in boot screen, then the built-in menu. */
static void graphicalBoot(const struct bootArgs *ba)
{
	uiInit(crabVersion);
	uiStatus(20, "Watchdogs stopped");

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

	/* The bring-ups print to the boot log only: no console is up. */
	u32 percent = 20;
	for (const struct bootStep &s : gSteps) {
		uiStatus(percent, "%s", s.title);
		if (const char *why = s.run(ba)) {
			uiFail("%s", why);
			return;
		}
		percent = s.percent;
	}
	menuRun(gVersion, gMenuHooks, inputsPointer(), &gScan);
}
#endif

extern "C" void crabMain(const struct bootArgs *ba, u64 loadBase)
{
	gLoadBase = loadBase;
	gBootArgs = ba; /* the kernel start needs RAM and video */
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

	snprintf(gVersion, sizeof(gVersion), "%s %s", crabVersion,
		 crabBuildTag);
	gMenuDemo = cmdlineHas(ba, "crab-menu-demo");
	bool verbose = crabVerbose || cmdlineHas(ba, "-v");
#if crabQt
	qtBoot(ba, &wdt, verbose);
#else
	(void)logHeader;
	if (verbose)
		verboseBoot(ba, gVersion, loadBase, &wdt, openMenu);
	graphicalBoot(ba);
#endif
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

volatile u32 gCrumb;

#if crabQt
/* `bits` squares of 24 px in a row at y: white for 1, grey for 0. */
static void drawBits(u32 y, u32 v, u32 bits)
{
	for (u32 i = 0; i < bits; i++) {
		bool one = (v >> (bits - 1 - i)) & 1;
		fbFill(40 + i * 32, y, 24, 24,
		       fbColor(one ? 0xffffff : 0x606060));
	}
}
#endif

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

#if crabQt
	/* No text on the panel without Qt: it turns red, the report goes
	 * to the boot log and the UART. */
	if (fbReady()) {
		fbFill(0, 0, fbWidth(), fbHeight(), fbColor(colorPanicBg));
		/* Row 1: the step (crumb.h); row 2: the exception class; row
		 * 3: the vector (sync 0/4, SError 3/7). */
		drawBits(40, gCrumb, 8);
		drawBits(80, (u32)((esr >> 26) & 0x3f), 6);
		drawBits(120, (u32)type, 4);
	}
	printf("crab-boot %s\n", gVersion);
	printf("step %u\n", gCrumb);
#else
	/* From the boot screen, switch to a full-screen text report. */
	if (!consoleReady() && fbReady()) {
		consoleSetColors(0xffffff, colorPanicBg);
		consoleInit();
		consoleClear();
		printf("crab-boot %s\n", crabVersion);
	}
#endif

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
#if !crabQt
	consoleFlush();
#endif
	halt();
}
