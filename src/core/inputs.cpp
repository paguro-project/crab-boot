// SPDX-License-Identifier: GPL-2.0
/*
 * Input devices (inputs.h): the USB HID boot keyboard and mouse the USB
 * enumeration configures, and the internal keyboard/trackpad on SPI (or
 * the SIO mailbox), all feeding the input ring (input.h).
 */
#include "inputs.h"

#include "adt.h"
#include "bootArgs.h"
#include "printf.h"
#include "string.h"
#include "sysreg.h"
#if crabQt
/* No console in a Qt build: nothing to flush before a wait. */
static inline void consoleFlush(void) {}
#else
#include "console.h"
#endif
#include "hid.h"
#include "input.h"
#include "spiHid.h"
#include "trackpad.h"
#include "usbBus.h"
#include "xhci.h"

/* USB HID boot keyboard found by the USB enumeration, pumped by
 * inputsPump. */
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
static u8 gMouseSlot; /* slot of the mouse, for inputsRelease */

/* Multitouch mode acknowledged. */
static bool gTrackpad;

/* USB boot mouse: pixels per count (counts are about 1/400 inch). */
constexpr s32 mousePxPerCount = 2;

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
 * USB boot mouse report (HID 1.11 B.2): buttons, then signed x and y
 * (+y down); byte 3 is the wheel when present (+ away from the user,
 * linux drivers/hid/usbhid/usbmouse.c REL_WHEEL). Turned into input
 * events, so the console and the boot menu read the mouse and the
 * trackpad the same way.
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
	struct inputEvent e = {};
	if (r[1] || r[2]) {
		e.type = InputType::pointer;
		e.dx = (s16)((s8)r[1] * mousePxPerCount);
		e.dy = (s16)((s8)r[2] * mousePxPerCount);
		InputQueue::push(e);
	}
	if (gMouse.len >= 4 && r[3]) {
		e = {};
		e.type = InputType::wheel;
		e.dy = (s8)r[3];
		InputQueue::push(e);
	}
	u8 changed = (u8)(r[0] ^ gMouse.buttons);
	for (u8 b = 0; b < 3; b++) {
		if (!((changed >> b) & 1))
			continue;
		e = {};
		e.type = InputType::button;
		e.code = (u8)(b + 1);
		e.state = (u8)((r[0] >> b) & 1);
		InputQueue::push(e);
	}
	gMouse.buttons = r[0];
	/* A shorter report must not replay the stale tail. */
	memset(gMouse.report, 0, sizeof(gMouse.report));
}

/*
 * One non-blocking pass over every input device: USB keyboard and mouse
 * reports and the internal keyboard/trackpad all land in the input ring.
 */
void inputsPump(void)
{
	Xhci *usb = usbBusController();
	if (gKbd.slot && usb &&
	    usb->pollInterruptIn(gKbd.ep, gKbd.report, sizeof(gKbd.report)))
		hidReportDefault(0, gKbd.report, sizeof(gKbd.report), nullptr);
	if (gMouse.ep >= 0 && usb &&
	    usb->pollInterruptIn(gMouse.ep, gMouse.report, gMouse.len))
		mouseReport();

	/* Internal keyboard/trackpad: one non-blocking pass, so
	 * reports land in the same input ring as the USB ones. Verbose: a raw
	 * packet on screen proves the transport even if the decoder is not. */
	if (spiHidUp())
		spiHidPoll(0, hidReportDefault, nullptr, 16);
	else if (hidUp())
		hidPump(0, hidVerboseReport, nullptr, 16);
}

/*
 * Phases P1/P2 first light (docs-untracked/INPUT-DRIVERS.md §4.4):
 * bring up the SPI HID transport and show what arrives, with a bounded
 * pump so a dead SIO cannot hang the boot.
 */
void inputsBringUp(const struct bootArgs *ba)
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

bool inputsTrackpad(void)
{
	return gTrackpad;
}

bool inputsUsbKeyboard(void)
{
	return gKbd.slot != 0;
}

bool inputsUsbMouse(void)
{
	return gMouse.ep >= 0;
}

bool inputsPointer(void)
{
	return gTrackpad || gMouse.ep >= 0;
}

bool inputsWantKeyboard(void)
{
	return gKbd.ep < 0;
}

bool inputsWantMouse(void)
{
	return gMouse.ep < 0;
}

void inputsAttachKeyboard(u8 slot, s32 ep)
{
	gKbd.slot = slot;
	gKbd.ep = ep;
}

void inputsAttachMouse(u8 slot, s32 ep, u16 mps)
{
	gMouse.ep = ep;
	gMouseSlot = slot;
	/* Buttons, x, y (B.2) plus the wheel byte many mice keep in boot
	 * mode (linux drivers/hid/usbhid/usbmouse.c reads data[3]); never
	 * more than the endpoint's packet. */
	gMouse.len = (u8)(mps < sizeof(gMouse.report) ? mps
						       : sizeof(gMouse.report));
}

void inputsRelease(u8 slot)
{
	if (gKbd.slot == slot) {
		gKbd.slot = 0;
		gKbd.ep = -1;
	}
	if (gMouseSlot == slot) {
		gMouseSlot = 0;
		gMouse.ep = -1;
	}
}
