// SPDX-License-Identifier: GPL-2.0
/*
 * Verbose boot (verbose.h): the full dump on a text console, scrolled
 * with the keyboard, trackpad or mouse, like macOS verbose boot.
 */
#include "verbose.h"

#include "adt.h"
#include "bootArgs.h"
#include "printf.h"
#include "string.h"
#include "sysreg.h"
#include "console.h"
#include "diag.h"
#include "input.h"
#include "inputs.h"
#include "keymap.h"
#include "usbBus.h"
#include "hid.h"
#include "spiHid.h"
#include "wdt.h"

/* Background of the boot screen (logo C array, see ui.cpp): the console
 * uses it too so the logo blends in. */
extern const u32 logoBg;

static const struct bootArgs *gBootArgs;
static void (*gOpenMenu)(const struct bootArgs *ba);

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
/* Console lines per wheel notch. */
constexpr s32 wheelLines = 3;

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

/* Verbose console: the input ring drives scrolling, the pointer and the
 * keys: echo line; Tab leaves the dump for the boot menu. */
static void pollInput(void)
{
	inputsPump();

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
		s32 dx, dy;
		if (inputPointerDelta(e, &dx, &dy))
			consolePointerMove(dx, dy);
		if (e.type == InputType::motion || e.type == InputType::finger) {
			trackpadScroll(e);
			continue;
		}
		if (e.type == InputType::pointer)
			continue;
		if (e.type == InputType::wheel) {
			/* Away from the user scrolls toward older lines. */
			consoleScrollBy(-(s32)e.dy * wheelLines);
			continue;
		}
		if (e.type == InputType::button) {
			if (e.state)
				echoClick(e.code);
			continue;
		}
		if (e.type != InputType::key)
			continue;
		if (e.code == keymapTab && e.state)
			gOpenMenu(gBootArgs);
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

void verboseBoot(const struct bootArgs *ba, const char *version, u64 loadBase,
		 const struct wdtState *wdt,
		 void (*openMenu)(const struct bootArgs *ba))
{
	consoleSetLogo(true);
	consoleSetColors(0xffffff, logoBg);
	consoleInit();
	consoleClear();

	printf("crab-boot %s - M0 (verbose)\n", version);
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
	usbBusBringUp(ba);
	inputsBringUp(ba);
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
	gBootArgs = ba;
	gOpenMenu = openMenu;
	printf("\nM0 done. %s%sTab: boot menu; hold the power button to "
	       "shut down.\n",
	       (inputsUsbKeyboard() || hidUp() || spiHidUp()) ? "<up>/<down> scroll; " : "",
	       inputsTrackpad() ? "trackpad: one finger moves the pointer, two "
			   "scroll; " : "");
	if (inputsUsbMouse())
		printf("USB mouse: moves the pointer, wheel scrolls.\n");
	printf("keys: ");
	consolePointerShow(inputsPointer());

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
