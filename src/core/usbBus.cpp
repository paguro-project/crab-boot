// SPDX-License-Identifier: GPL-2.0
/*
 * The USB bus (usbBus.h): xHCI bring-up, enumeration through hubs, the
 * rescan behind R in the menu, and what went wrong for the menu.
 */
#include "usbBus.h"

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
#include "drive.h"
#include "hpm.h"
#include "inputs.h"
#include "progress.h"
#include "usbhost.h"
#include "usbStorage.h"
#include "xhci.h"

static Xhci *gUsb;
/*
 * What the USB bring-up saw, so the menu can say why no drive is listed
 * without the verbose log: the stage that failed, ports with a
 * connection, devices addressed, and the mass storage outcome.
 */
static struct {
	const char *failed;   /* bring-up stage that failed, or null */
	u32 ports, connected, devices;
	bool mscSeen;
	const char *mscError; /* why the drive was not usable */
	char enumError[64];   /* first enumeration failure */
} gUsbDiag;

/*
 * Short USB topology for the menu when no drive is found: each device as
 * "<path> <class> <vid>:<pid> <speed>", each hub with its connected
 * ports, and ports that connected but failed. Path is the root port, then
 * one hub port per tier ("1.3").
 */
static char gUsbTree[192];

[[gnu::format(printf, 1, 2)]] static void treeAdd(const char *fmt, ...)
{
	sizeT n = strlen(gUsbTree);
	if (n + 4 >= sizeof(gUsbTree))
		return;
	if (n) {
		memcpy(gUsbTree + n, "  ", 3);
		n += 2;
	}
	vaList ap;
	__builtin_va_start(ap, fmt);
	vsnprintf(gUsbTree + n, sizeof(gUsbTree) - n, fmt, ap);
	__builtin_va_end(ap);
}

static const char *usbPath(const struct usbAttach &at)
{
	static char buf[24];
	u32 n = (u32)snprintf(buf, sizeof(buf), "%u", at.rootPort);
	for (u32 r = at.route; r && n + 3 < sizeof(buf); r >>= 4)
		n += (u32)snprintf(buf + n, sizeof(buf) - n, ".%u", r & 0xf);
	return buf;
}

/* Keeps the first enumeration failure for the menu. */
static void enumFailed(const struct usbAttach &at, const char *what)
{
	treeAdd("%s failed", usbPath(at));
	if (gUsbDiag.enumError[0])
		return;
	if (at.route)
		snprintf(gUsbDiag.enumError, sizeof(gUsbDiag.enumError),
			 "port %u route 0x%x: %s", at.rootPort, at.route, what);
	else
		snprintf(gUsbDiag.enumError, sizeof(gUsbDiag.enumError),
			 "port %u: %s", at.rootPort, what);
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
constexpr u16 hubChangeConnection = 1u << 0; /* wPortChange */
constexpr u16 hubChangeReset = 1u << 4;
/* Hub tiers crab-boot follows below a root port (route string allows 5). */
constexpr u32 usbMaxHubDepth = 4;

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

static bool usbEnumerate(Xhci &usb, const struct usbAttach &at, u32 depth,
			 u8 *slotOut = nullptr);


/* Known hubs, so R in the menu can look at their empty ports again. */
constexpr u32 maxHubs = 4;
static struct knownHub {
	u8 slot, depth, ports; /* slot 0: free entry */
	u8 child[16];          /* slot of the device on each port, 0 if none */
	struct usbAttach at;
} gHubs[maxHubs];

/* Slot of the device on each root port, 0 if none, so R in the menu can
 * tell a hub or drive that was unplugged from the Mac itself. */
constexpr u32 maxRootPorts = 32; /* the boot scan's port bitmask */
static u8 gRootChild[maxRootPorts];
/* Root ports counted in gUsbDiag.connected, one bit per port. */
static u32 gRootConnected;

/*
 * Reset hub port `p` and enumerate what is on it: up to two tries, each
 * a port reset (USB 2.0 11.24.2.7.1.5), 20 ms of reset recovery and the
 * enumeration. Returns true once the device was identified.
 */
static bool hubPortAttach(Xhci &usb, u8 slot, const struct usbAttach &at,
			  u32 depth, u8 p, u8 *childSlot)
{
	bool hubHigh = usb.slotSpeed(slot) == speedHigh;
	u16 st = 0, ch = 0;
	if (!hubPortStatus(usb, slot, p, &st, &ch)) {
		printf("usb: hub slot %u port %u: status failed\n",
		       slot, p);
		return false;
	}
	if (!(st & hubPortConnection)) {
		/* wPortStatus bit 8 = port power (USB 2.0 11.24.2.7). */
		printf("usb: hub slot %u port %u: empty (status 0x%04x "
		       "change 0x%04x)\n",
		       slot, p, st, ch);
		return false;
	}

	for (u32 t = 1; t <= 2; t++) {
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
		usbDelayMs(20); /* reset recovery, USB 2.0 7.1.7.5 */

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
		/* A second reset and try if the first one failed. */
		if (usbEnumerate(usb, child, depth + 1, childSlot))
			return true;
	}
	return false;
}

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
	progressReport(0, 0, "USB hub with %u ports: waiting for devices",
		       ports);

	/*
	 * Devices connect at their own pace after port power: a receiver at
	 * once, a USB 3 drive only after its bridge has started and its
	 * SuperSpeed attempt failed (only the hub's USB 2 side runs here),
	 * which can take seconds. Wait at least 3 s, then until no new port
	 * has connected for 1.5 s, at most 8 s; then the 100 ms connect
	 * debounce (USB 2.0 7.1.7.3). R in the menu looks again later.
	 */
	u32 seen = 0;
	u32 seenMs[16] = {};
	u64 t0 = timerMs();
	u64 hardEnd = t0 + 8000, quietEnd = t0 + 3000;
	while (timerMs() < hardEnd && timerMs() < quietEnd) {
		for (u8 p = 1; p <= ports; p++) {
			u16 st = 0, ch = 0;
			if (!(seen & (1u << p)) &&
			    hubPortStatus(usb, slot, p, &st, &ch) &&
			    (st & hubPortConnection)) {
				seen |= 1u << p;
				seenMs[p] = (u32)(timerMs() - t0);
				u64 q = timerMs() + 1500;
				if (q > quietEnd)
					quietEnd = q;
			}
		}
		usbDelayMs(20);
	}
	usbDelayMs(100);
	{
		char conn[64];
		u32 n = 0;
		conn[0] = 0;
		for (u8 p = 1; p <= ports && n + 10 < sizeof(conn); p++)
			if (seen & (1u << p))
				n += (u32)snprintf(conn + n, sizeof(conn) - n,
						   "%s%u@%ums", n ? "," : "", p,
						   seenMs[p]);
		treeAdd("[%u ports, on: %s]", ports, n ? conn : "none");
	}

	struct knownHub *k = nullptr;
	for (u32 h = 0; h < maxHubs && !k; h++)
		if (!gHubs[h].slot)
			k = &gHubs[h];
	if (k) {
		*k = {};
		k->slot = slot;
		k->depth = (u8)depth;
		k->ports = ports;
		k->at = at;
	}
	for (u8 p = 1; p <= ports; p++) {
		u8 cs = 0;
		if (hubPortAttach(usb, slot, at, depth, p, &cs) && k)
			k->child[p] = cs;
	}
}

/*
 * Forgets an unplugged device: the drive, keyboard or mouse it was, and
 * for a hub everything below it; then releases its slot and endpoints.
 */
static void usbRelease(Xhci &usb, u8 slot)
{
	if (!slot)
		return;
	for (u32 h = 0; h < maxHubs; h++) {
		if (gHubs[h].slot != slot)
			continue;
		gHubs[h].slot = 0;
		for (u8 p = 1; p <= gHubs[h].ports; p++)
			usbRelease(usb, gHubs[h].child[p]);
	}
	if (gUsbDiag.devices)
		gUsbDiag.devices--;
	if (driveRelease(slot)) {
		gUsbDiag.mscSeen = false;
		gUsbDiag.mscError = nullptr;
	}
	inputsRelease(slot);
	usb.disableSlot(slot);
}

/*
 * Reset root port `p` and enumerate what is on it (a hub: everything
 * below it too). USB 2.0 speed is only known after the reset: high-speed
 * devices chirp during it (USB 2.0 7.1.7.5), and they get 10 ms of reset
 * recovery before SET_ADDRESS (TRSTRCY, 20 ms here). Up to three
 * attempts, as linux hub.c does for a device that fails its first
 * descriptor reads. Returns the device's slot, 0 if it was not
 * identified.
 */
static u8 rootPortAttach(Xhci &usb, u32 p)
{
	struct usbAttach at;
	at.rootPort = p;
	for (u32 t = 1; t <= 3; t++) {
		if (!usb.resetPort(p)) {
			printf("usb: port %u: reset failed\n", p);
			enumFailed(at, "port reset failed");
			usbDelayMs(100);
			continue;
		}
		usbDelayMs(20);
		u32 sc = usb.portStatus(p);
		printf("usb: port %u up, %s (try %u)\n", p,
		       portSpeedName((sc & portSpeedMask) >> portSpeedShift), t);
		u8 slot = 0;
		if (usbEnumerate(usb, at, 0, &slot))
			return slot;
		usbDelayMs(100);
	}
	return 0;
}

/*
 * R in the menu: no hot-plug events are handled, but each root port and
 * each port of a known hub is looked at again. A device that left (no
 * connection, or a connect change: unplugged and plugged back) is
 * forgotten, with everything below it for a hub; whatever is connected
 * on a free port is enumerated, so a hub plugged back into the Mac is
 * set up again and powers its ports. Returns true if anything changed.
 */
static bool usbBusRestart(void);
static bool usbControllerUp(void);
static void usbPortsScan(Xhci &usb);
static bool gDwc3; /* the machine's DWC3, not QEMU's plain xHCI */

bool usbBusRescan(void)
{
	if (!gUsb) {
		/* A restart that failed: try the whole bring-up again. */
		if (!gDwc3)
			return false;
		gUsbDiag = {};
		gUsbTree[0] = 0;
		if (usbControllerUp())
			usbPortsScan(*gUsb);
		return true;
	}
	Xhci &usb = *gUsb;
	bool changed = false;

	/* Root ports first: a hub that left takes its ports out of gHubs
	 * before they are asked for a status that would only time out. */
	for (u32 p = 1; p <= usb.maxPorts() && p < maxRootPorts; p++) {
		u32 sc = usb.portStatus(p);
		bool here = sc & portCcs;
		bool replug = sc & portCsc;
		if (replug)
			usb.clearPortChange(p, portCsc);
		if (gRootChild[p] && (!here || replug)) {
			if (!changed)
				gUsbTree[0] = 0;
			changed = true;
			struct usbAttach gone;
			gone.rootPort = p;
			treeAdd("R: %s removed", usbPath(gone));
			u8 cs = gRootChild[p];
			gRootChild[p] = 0;
			usbRelease(usb, cs);
		}
		if (here != bool(gRootConnected & (1u << p))) {
			gRootConnected ^= 1u << p;
			if (here)
				gUsbDiag.connected++;
			else if (gUsbDiag.connected)
				gUsbDiag.connected--;
		}
		if (gRootChild[p] || !here)
			continue;
		if (!changed)
			gUsbTree[0] = 0;
		changed = true;
		printf("usb: R: port %u connected\n", p);
		usbDelayMs(100); /* connect debounce */
		gRootChild[p] = rootPortAttach(usb, p);
	}

	/* The machine, nothing left on its own port: only a restart sees
	 * what is plugged in next (usbBusRestart). */
	bool rootEmpty = true;
	for (u32 p = 1; p < maxRootPorts; p++)
		if (gRootChild[p])
			rootEmpty = false;
	if (gDwc3 && rootEmpty)
		return usbBusRestart();

	for (u32 h = 0; h < maxHubs; h++) {
		struct knownHub &k = gHubs[h];
		for (u8 p = 1; k.slot && p <= k.ports; p++) {
			u16 st = 0, ch = 0;
			if (!hubPortStatus(usb, k.slot, p, &st, &ch))
				continue;
			bool here = st & hubPortConnection;
			bool replug = ch & hubChangeConnection;
			if (replug)
				hubPortFeature(usb, k.slot, false,
					       hubFeatCPortConnection, p);
			if (k.child[p] && (!here || replug)) {
				if (!changed)
					gUsbTree[0] = 0;
				changed = true;
				struct usbAttach gone = k.at;
				gone.route |= (u32)p << (4 * k.depth);
				treeAdd("R: %s removed", usbPath(gone));
				u8 cs = k.child[p];
				k.child[p] = 0;
				usbRelease(usb, cs);
			}
			if (k.child[p] || !here)
				continue;
			if (!changed)
				gUsbTree[0] = 0;
			changed = true;
			usbDelayMs(100); /* connect debounce */
			u8 cs = 0;
			if (hubPortAttach(usb, k.slot, k.at, k.depth, p, &cs))
				k.child[p] = cs;
		}
	}
	return changed;
}

/*
 * Address one device, read its descriptors, and either configure a HID
 * boot keyboard or, for a hub, enumerate what hangs below it. Returns
 * false when the device could not be addressed or its descriptors not
 * read (the slot is released, so the caller may reset and retry); true
 * once it was identified, whatever happens next.
 */
static bool usbEnumerate(Xhci &usb, const struct usbAttach &at, u32 depth,
			 u8 *slotOut)
{
	alignas(8) static u8 cfgDesc[256];
	alignas(8) static u8 devDesc[18];

	u8 slot = usb.addressDevice(at);
	if (!slot) {
		printf("usb: port %u route 0x%x: no slot for the device\n",
		       at.rootPort, at.route);
		enumFailed(at, "SET_ADDRESS failed");
		return false;
	}
	if (slotOut)
		*slotOut = slot;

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
		enumFailed(at, "device descriptor read failed");
		usb.disableSlot(slot);
		return false;
	}
	printf("usb: slot %u: vid 0x%02x%02x pid 0x%02x%02x class 0x%02x\n",
	       slot, devDesc[9], devDesc[8], devDesc[11], devDesc[10],
	       devDesc[4]);
	printHex(devDesc, 18);

	/* Configuration descriptor: header first, then the whole thing. */
	const u8 getCfgHead[8] = { 0x80, 6, 0x00, 0x02, 0, 0, 9, 0 };
	if (!usb.controlTransfer(slot, getCfgHead, cfgDesc, 9, true)) {
		printf("usb: slot %u: GET_DESCRIPTOR(config) failed\n", slot);
		enumFailed(at, "config descriptor read failed");
		usb.disableSlot(slot);
		return false;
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
		enumFailed(at, "config read failed");
		usb.disableSlot(slot);
		return false;
	}
	printf("usb: slot %u: config %u bytes, %u interfaces\n", slot, total,
	       cfgDesc[4]);
	gUsbDiag.devices++;
	/* Device class, else that of the first interface descriptor. */
	u8 cls = devDesc[4];
	for (u32 d = 0; d + 9 <= total && cfgDesc[d] >= 2; d += cfgDesc[d])
		if (cfgDesc[d + 1] == 4) {
			if (!cls)
				cls = cfgDesc[d + 5];
			break;
		}
	{
		static const char speedTag[] = "?FLHS";
		u32 sp = usb.slotSpeed(slot);
		const char *name = cls == 0x09	 ? "hub"
				   : cls == 0x03 ? "hid"
				   : cls == 0x08 ? "storage"
						 : nullptr;
		char other[8];
		if (!name) {
			snprintf(other, sizeof(other), "0x%02x", cls);
			name = other;
		}
		treeAdd("%s %s %02x%02x:%02x%02x %c", usbPath(at), name,
			devDesc[9], devDesc[8], devDesc[11], devDesc[10],
			sp < sizeof(speedTag) - 1 ? speedTag[sp] : '?');
		progressReport(0, 0, "USB %s on port %s", name, usbPath(at));
	}
	printHex(cfgDesc, total);

	/* Hub: device class 9 (USB 2.0 11.23.1). Configure, then walk it. */
	if (devDesc[4] == 0x09) {
		const u8 setConfig[8] = { 0x00, 9, cfgDesc[5], 0, 0, 0, 0, 0 };
		if (!usb.controlTransfer(slot, setConfig, nullptr, 0, false)) {
			printf("usb: slot %u: SET_CONFIGURATION failed\n",
			       slot);
			return true;
		}
		if (depth >= usbMaxHubDepth) {
			printf("usb: slot %u: hub too deep, skipped\n", slot);
			return true;
		}
		usbHub(usb, slot, at, depth);
		return true;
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
	/*
	 * Mass storage, Bulk-Only Transport with SCSI (interface 08/06/50).
	 * Only alternate setting 0: UAS drives offer BOT there and UAS on
	 * setting 1 (linux drivers/usb/storage/uas-detect.h), and setting 0
	 * is what SET_CONFIGURATION selects.
	 */
	struct bulkDesc {
		u8 addr = 0;
		u16 mps = 0;
		u8 burst = 0;
	};
	struct {
		u8 iface = 0xff;
		bool cur = false; /* the endpoints that follow are its own */
		struct bulkDesc in, out;
		struct bulkDesc *last = nullptr; /* for the SS companion */
	} msc;
	for (u32 d = 0; d + 2 <= total;) {
		u32 len = cfgDesc[d];
		if (len < 2 || d + len > total)
			break;
		if (cfgDesc[d + 1] == 4 && len >= 9) {
			msc.cur = msc.iface == 0xff && cfgDesc[d + 3] == 0 &&
				  cfgDesc[d + 5] == mscClass &&
				  cfgDesc[d + 6] == mscSubclassScsi &&
				  cfgDesc[d + 7] == mscProtocolBot;
			if (msc.cur)
				msc.iface = cfgDesc[d + 2];
			msc.last = nullptr;
		}
		if (cfgDesc[d + 1] == 5 && len >= 7 && msc.cur &&
		    (cfgDesc[d + 3] & 3) == 2) {
			u8 addr = cfgDesc[d + 2];
			struct bulkDesc &b = (addr & 0x80) ? msc.in : msc.out;
			if (!b.addr) {
				b.addr = addr;
				b.mps = (u16)(cfgDesc[d + 4] |
					      (cfgDesc[d + 5] << 8)) & 0x7ff;
				msc.last = &b;
			}
		} else if (cfgDesc[d + 1] == 0x30 && len >= 6 && msc.last) {
			/* SuperSpeed endpoint companion (USB 3.2 9.6.7). */
			msc.last->burst = cfgDesc[d + 2];
			msc.last = nullptr;
		}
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
	s32 kbdEp = k.ep && inputsWantKeyboard()
		? usb.configureInterruptIn(slot, k.ep, k.mps, k.interval) : -1;
	s32 mouseEp = m.ep && inputsWantMouse()
		? usb.configureInterruptIn(slot, m.ep, m.mps, m.interval) : -1;
	s32 mscIn = -1, mscOut = -1;
	if (msc.in.addr && msc.out.addr && !driveReady()) {
		mscIn = usb.configureBulk(slot, msc.in.addr, msc.in.mps,
					  msc.in.burst);
		mscOut = usb.configureBulk(slot, msc.out.addr, msc.out.mps,
					   msc.out.burst);
	}
	const u8 setConfig[8] = { 0x00, 9, cfgDesc[5], 0, 0, 0, 0, 0 };
	if (!usb.controlTransfer(slot, setConfig, nullptr, 0, false)) {
		printf("usb: slot %u: SET_CONFIGURATION failed\n", slot);
		return true;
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
		inputsAttachKeyboard(slot, kbdEp);
		printf("usb: slot %u: HID boot keyboard, ep %u IN, mps %u, "
		       "interval %u\n", slot, k.ep, k.mps, k.interval);
	}
	if (mouseEp >= 0) {
		bootProtocol(m.iface);
		inputsAttachMouse(slot, mouseEp, m.mps);
		printf("usb: slot %u: HID boot mouse, ep %u IN, mps %u, "
		       "interval %u\n", slot, m.ep, m.mps, m.interval);
	}
	if (mscIn >= 0 && mscOut >= 0) {
		gUsbDiag.mscSeen = true;
		gUsbDiag.mscError = driveAttach(usb, slot, msc.iface, mscIn,
						mscOut);
	}
	return true;
}

/* The ADT, kept for a restart from R (usbBusRestart). */
static struct adt gAdt;

/* The controller up to a running xHCI: on the machine the USB-C port
 * controller, the DWC3 and its USB2 PHY first. Sets gUsb. */
static bool usbControllerUp(void)
{
	const struct adtNodeHdr *xhciNode = findXhciNode(&gAdt);
	u64 regs = 0;
	if (xhciNode) {
		regs = adtRegPa(&gAdt, xhciNode, adtParent(&gAdt, xhciNode), 0);
		if (!regs) {
			printf("usb: xhci node has no reg\n");
			gUsbDiag.failed = "xHCI node has no registers";
			return false;
		}
	} else if (adtFindByCompat(&gAdt, "usb-drd")) {
		/* The USB-C port controller first: asleep, it gives the
		 * port no VBUS and a bus-powered hub never connects (b16:
		 * PORTSC pp 1, pls 5, no CCS on both ports). */
		gDwc3 = true;
		u32 hpms = hpmPowerUp(&gAdt);
		printf("usb: %u usb-c controller(s) in S0\n", hpms);
		UsbHost r = usbHostBringUp(&gAdt, &regs);
		if (r != UsbHost::ok) {
			printf("usb: dwc3 bring-up failed: %s\n",
			       usbHostName(r));
			gUsbDiag.failed = usbHostName(r);
			return false;
		}
		printf("usb: dwc3 in host mode, xHCI window 0x%llx\n", regs);
	} else {
		printf("usb: no xHCI node in the ADT\n");
		gUsbDiag.failed = "no USB controller in the device tree";
		return false;
	}

	static Xhci usb;
	if (!usb.init(regs)) {
		printf("usb: init failed\n");
		gUsbDiag.failed = "xHCI init failed";
		return false;
	}
	gUsb = &usb;
	printf("usb: xHCI @ 0x%llx, %u ports, %u slots\n", regs, usb.maxPorts(),
	       usb.slotCount());
	return true;
}

/* Powers the root ports, waits for connections and enumerates them. */
static void usbPortsScan(Xhci &usb)
{
	/*
	 * Power every port, then wait for connections on all of them at
	 * once: a bus-powered hub needs VBUS, its own power-up and the
	 * 100 ms connect debounce; a USB 3 drive first tries SuperSpeed and
	 * only connects on the USB 2 port once that fails. Wait until no
	 * new port has connected for 1 s, at most 3 s.
	 */
	gUsbDiag.ports = usb.maxPorts();
	progressReport(0, 0, "Waiting for devices on %u USB ports",
		       usb.maxPorts());
	for (u32 p = 1; p <= usb.maxPorts(); p++)
		usb.setPortPower(p);
	u32 seen = 0;
	u64 hardEnd = timerMs() + 3000, quietEnd = hardEnd;
	while (timerMs() < hardEnd && timerMs() < quietEnd)
		for (u32 p = 1; p <= usb.maxPorts(); p++)
			if (!(seen & (1u << p)) && (usb.portStatus(p) & portCcs)) {
				seen |= 1u << p;
				quietEnd = timerMs() + 1000;
			}

	for (u32 p = 1; p <= usb.maxPorts(); p++) {
		u32 sc = usb.portStatus(p);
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
		gUsbDiag.connected++;
		u8 slot = rootPortAttach(usb, p);
		if (p < maxRootPorts) {
			gRootChild[p] = slot;
			gRootConnected |= 1u << p;
		}
	}
}

void usbBusBringUp(const struct bootArgs *ba)
{
	u64 pa = baKvaToPa(ba, ba->deviceTree);

	if (!adtInit(&gAdt, (const void *)(uintptrT)pa, ba->deviceTreeSize))
		return;

	printf("\nusb: xHCI bring-up...\n");
	consoleFlush(); /* port polling and transfers wait */
	if (usbControllerUp())
		usbPortsScan(*gUsb);
}

/*
 * R on the machine with nothing on the Mac's own port: the whole
 * controller down and up again, as linux dwc3-apple.c does on every
 * cable change. The USB-C controller resets the eUSB2 repeater on each
 * (dis)connect; until the PHY is reset too, PORTSC never shows the next
 * device, so a hub plugged back in stays dark. Every device is let go
 * first, while the xHCI still runs its commands.
 */
static bool usbBusRestart(void)
{
	Xhci &usb = *gUsb;
	printf("usb: R: restarting the controller\n");
	for (u32 p = 1; p < maxRootPorts; p++) {
		u8 cs = gRootChild[p];
		gRootChild[p] = 0;
		usbRelease(usb, cs);
	}
	usb.shutdown();
	gUsb = nullptr;
	usbHostShutdown(&gAdt);
	usbDelayMs(20);

	for (u32 h = 0; h < maxHubs; h++)
		gHubs[h] = {};
	gRootConnected = 0;
	gUsbDiag = {};
	gUsbTree[0] = 0;
	if (!usbControllerUp())
		return true;
	usbPortsScan(*gUsb);
	return true;
}

const char *usbBusReason(void)
{
	static char buf[128];
	if (gUsbDiag.failed)
		snprintf(buf, sizeof(buf), "USB: %s.", gUsbDiag.failed);
	else if (!gUsbDiag.ports)
		snprintf(buf, sizeof(buf), "USB did not start.");
	else if (gUsbDiag.enumError[0] && !gUsbDiag.devices)
		snprintf(buf, sizeof(buf), "USB: %s.", gUsbDiag.enumError);
	else if (!gUsbDiag.connected)
		snprintf(buf, sizeof(buf), "USB: nothing connected on the %u "
			 "ports of this controller.", gUsbDiag.ports);
	else if (gUsbDiag.mscSeen)
		snprintf(buf, sizeof(buf), "USB storage found, but %s.",
			 gUsbDiag.mscError ? gUsbDiag.mscError : "unusable");
	else
		snprintf(buf, sizeof(buf), "USB: %u device(s) on %u port(s), "
			 "none is a drive.",
			 gUsbDiag.devices, gUsbDiag.connected);
	return buf;
}

/* Loading progress in the menu's notice, about every 4 MiB. */

Xhci *usbBusController(void)
{
	return gUsb;
}

const char *usbBusTree(void)
{
	return gUsbTree;
}

void usbBusShutdown(void)
{
	if (gUsb)
		gUsb->shutdown();
}
