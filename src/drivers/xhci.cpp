// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal xHCI host controller: see xhci.h. Everything is polled and every
 * DMA buffer is static, so the whole controller state fits in .bss.
 */

#include "xhci.h"

#include "printf.h"
#include "types.h"

/* Capability registers (offset 0x00). */
constexpr u32 capHciVersion = 0x00;
constexpr u32 capHcParams1 = 0x04;
constexpr u32 capDbOff = 0x14;
constexpr u32 capRtsoff = 0x18;

/* Operational registers, relative to CAPLENGTH. */
constexpr u32 opUsbcmd = 0x00;
constexpr u32 opUsbsts = 0x04;
constexpr u32 opCrcreLow = 0x18;
constexpr u32 opCrcreHigh = 0x1c;
constexpr u32 opDcbaapLow = 0x30;
constexpr u32 opDcbaapHigh = 0x34;
constexpr u32 opPortBase = 0x400; /* PORTSC of port 1, stride 0x10 */

/* USBCMD / USBSTS bits. */
constexpr u32 cmdRs = 1u << 0;  /* run/stop */
constexpr u32 cmdHcRst = 1u << 1;
constexpr u32 stsHch = 1u << 0; /* host controller halted */

/* CRCR bit: command ring run. */
constexpr u64 crcreCrr = 1ull << 3;

/* TRB control word (DW3). */
constexpr u32 trbCycle = 1u << 0;
constexpr u32 trbIoc = 1u << 5;
constexpr u32 trbTypeShift = 10;
constexpr u32 trbTypeMask = 0x3f;
constexpr u32 trbDir = 1u << 16; /* 1 = IN */
constexpr u32 trbIdt = 1u << 6;  /* setup TRB: IDT, mandatory */
constexpr u32 trbSlotShift = 24;

/* TRB types (xHCI spec 6.4). */
constexpr u32 trbSetup = 2;
constexpr u32 trbData = 3;
constexpr u32 trbStatus = 4;
constexpr u32 cmdEnableSlot = 9;
constexpr u32 cmdAddressDevice = 11;
constexpr u32 cmdConfigureEndpoint = 23;

/* Endpoint context fields (xHCI spec 6.4.5, as Linux lays them out). */
constexpr u32 epStateRunning = 1;
constexpr u32 epIntervalShift = 16;
constexpr u32 epTypeIntIn = 7; /* Linux's INT_IN_EP */

/* Interrupter 0 registers, relative to the runtime space: slot 0 is
 * MFINDEX, interrupters start one stride later. */
constexpr u32 intrBase = 0x20;
constexpr u32 intrErstsz = 0x08;
constexpr u32 intrErstbaLow = 0x10;
constexpr u32 intrErstbaHigh = 0x14;
constexpr u32 intrErdpLow = 0x18;
constexpr u32 intrErdpHigh = 0x1c;
constexpr u32 erdpEhb = 1u << 3;

/* Sizes: no heap, so every ring is a fixed array. The command ring is
 * re-armed through CRCR after every command; the EP0 ring is linear and
 * large enough for a descriptor dump (R2/R3 will manage it properly). */
constexpr u32 cmdRingTrbs = 8;
constexpr u32 ep0RingTrbs = 64;
constexpr u32 eventRingTrbs = 32;
/* QEMU's xHCI models 64 slots by default; keep the DCBAAP room for that. */
constexpr u32 maxSlots = 64;

alignas(64) static struct trb cmdRing[cmdRingTrbs];
alignas(64) static struct trb ep0Ring[ep0RingTrbs];
alignas(64) static struct trb eventRing[eventRingTrbs];
/* One TRB per interrupt transfer: the ring wraps after every report. */
alignas(64) static struct trb intRing[1];
alignas(64) static u32 intEpCtx[8];
alignas(64) static u64 dcbaa[maxSlots];
/* Output contexts: 32-byte slot context plus 31 EP contexts of 32 bytes,
 * as the Address Device command writes them back. */
alignas(64) static u8 outCtx[maxSlots][32 + 31 * 32];
alignas(64) static u32 eventSegTable[4]; /* one segment: addr lo/hi, size */
alignas(64) static struct inputContext inputCtx;

static u64 trbPa(const struct trb *t)
{
	return (u64)(uintptrT)(const void *)t;
}

/* Builds a control word: type, cycle bit, plus optional extra bits. */
static u32 trbCtrl(u32 type, u32 extra = 0)
{
	return (type << trbTypeShift) | trbCycle | extra;
}

u32 Xhci::rd32(u32 off) const
{
	return *(const volatile u32 *)(uintptrT)(regs_ + off);
}

void Xhci::wr32(u32 off, u32 val)
{
	*(volatile u32 *)(uintptrT)(regs_ + off) = val;
}

bool Xhci::init(u64 regs)
{
	regs_ = regs;

	u32 cap = rd32(capHciVersion);
	capLen_ = cap & 0xff;
	u32 hcs1 = rd32(capHcParams1);
	slotCount_ = hcs1 & 0xff;
	maxPorts_ = (hcs1 >> 24) & 0xff;
	doorbell_ = regs + rd32(capDbOff);
	rtOff_ = rd32(capRtsoff);

	if (capLen_ < 0x20 || maxPorts_ == 0 || maxPorts_ > 16 ||
	    slotCount_ == 0 || slotCount_ > maxSlots) {
		printf("xhci: implausible caps (caplen %u ports %u slots %u)\n",
		       capLen_, maxPorts_, slotCount_);
		return false;
	}

	/* Host controller reset; the model clears HCRST itself. */
	wr32(capLen_ + opUsbcmd, cmdHcRst);
	for (u32 i = 0; i < 1000000 && rd32(capLen_ + opUsbcmd) & cmdHcRst; i++)
		;
	if (rd32(capLen_ + opUsbcmd) & cmdHcRst) {
		printf("xhci: HCREST did not clear\n");
		return false;
	}

	/* Device context base address array (64-byte aligned); each slot
	 * points at its zeroed output context. */
	for (u32 i = 0; i < maxSlots; i++)
		dcbaa[i] = (u64)(uintptrT)outCtx[i];
	wr32(capLen_ + opDcbaapLow, (u32)(uintptrT)dcbaa);
	wr32(capLen_ + opDcbaapHigh, 0);

	/* One event ring segment of `eventRingTrbs` TRBs. */
	u64 segPa = (u64)(uintptrT)eventSegTable;
	u64 ringPa = trbPa(eventRing);
	eventSegTable[0] = (u32)ringPa;
	eventSegTable[1] = (u32)(ringPa >> 32);
	eventSegTable[2] = eventRingTrbs;
	eventSegTable[3] = 0;
	wr32(rtOff_ + intrBase + intrErstsz, 1);
	wr32(rtOff_ + intrBase + intrErstbaLow, (u32)segPa);
	wr32(rtOff_ + intrBase + intrErstbaHigh, (u32)(segPa >> 32));
	wr32(rtOff_ + intrBase + intrErdpLow, (u32)ringPa | erdpEhb);
	wr32(rtOff_ + intrBase + intrErdpHigh, (u32)(ringPa >> 32));

	/* Command ring: CRCR low arms, CRCR high loads the ring base. */
	cmdRing_ = trbPa(cmdRing);
	wr32(capLen_ + opCrcreLow, (u32)(cmdRing_ & ~0x3full) | (u32)crcreCrr);
	wr32(capLen_ + opCrcreHigh, (u32)(cmdRing_ >> 32));

	wr32(capLen_ + opUsbcmd, cmdRs);
	for (u32 i = 0; i < 1000000 && rd32(capLen_ + opUsbsts) & stsHch; i++)
		;
	if (rd32(capLen_ + opUsbsts) & stsHch) {
		printf("xhci: controller did not start\n");
		return false;
	}
	return true;
}

u32 Xhci::portStatus(u32 port) const
{
	return rd32(capLen_ + opPortBase + (port - 1) * 0x10);
}

bool Xhci::setPortPower(u32 port)
{
	u32 off = capLen_ + opPortBase + (port - 1) * 0x10;
	u32 sc = rd32(off);
	if (sc & portPp)
		return true;
	wr32(off, sc | portPp);
	/* Wait for the power bit to take effect (QEMU never sets LWS). */
	for (u32 i = 0; i < 1000000; i++)
		if (rd32(off) & portPp)
			return true;
	return false;
}

bool Xhci::resetPort(u32 port)
{
	u32 off = capLen_ + opPortBase + (port - 1) * 0x10;
	wr32(off, rd32(off) | portPr);
	for (u32 i = 0; i < 1000000; i++)
		if (!(rd32(off) & portPr))
			return (rd32(off) & portCcs) != 0;
	return false;
}

bool Xhci::waitEvent(u32 type, u32 *status, u32 *control, u32 spin)
{
	for (u32 i = 0; i < spin; i++) {
		const struct trb *t = &eventRing[evIdx_];
		if ((t->control & trbCycle) != (evCycle_ ? 1 : 0))
			continue;
		u32 evType = (t->control >> trbTypeShift) & trbTypeMask;
		if (status)
			*status = t->status;
		if (control)
			*control = t->control;
		evIdx_++;
		if (evIdx_ >= eventRingTrbs) {
			evIdx_ = 0;
			evCycle_ = !evCycle_;
		}
		u64 erdp = trbPa(&eventRing[evIdx_]);
		wr32(rtOff_ + intrBase + intrErdpLow, (u32)erdp | erdpEhb);
		wr32(rtOff_ + intrBase + intrErdpHigh, (u32)(erdp >> 32));
		if (evType == type)
			return true;
	}
	return false;
}

u8 Xhci::addressDevice(u32 port)
{
	/* Enable a slot: one command TRB, kick, wait for the completion. */
	wr32(capLen_ + opCrcreLow, (u32)(cmdRing_ & ~0x3full) | (u32)crcreCrr);
	wr32(capLen_ + opCrcreHigh, (u32)(cmdRing_ >> 32));
	cmdRing[0] = { 0, 0, trbCtrl(cmdEnableSlot) | trbIoc };
	*(volatile u32 *)(uintptrT)doorbell_ = 0;
	u32 status, control;
	if (!waitEvent(evCommandComplete, &status, &control) ||
	    (status >> 24) != ccSuccess)
		return 0;
	u8 slot = (control >> trbSlotShift) & 0xff;
	if (!slot)
		return 0;

	/* Input context: slot on `port` directly under the root hub, EP0 with
	 * a control endpoint and its own (empty) ring. */
	inputCtx.ic[0] = 0;
	inputCtx.ic[1] = 3;
	inputCtx.slot[0] = 0;        /* no hub in between */
	inputCtx.slot[1] = port << 16; /* root hub port number */
	inputCtx.slot[2] = 0;        /* interrupter 0 */
	inputCtx.slot[3] = 0;
	u64 ep0RingPa = trbPa(ep0Ring);
	inputCtx.ep[0] = 0; /* state 0, interval 2^0 */
	inputCtx.ep[1] = (4 << 3) | (64 << 16); /* ET_CONTROL, MPS 64, mult 0 */
	inputCtx.ep[2] = (u32)(ep0RingPa & ~0xfull) | 1; /* cycle 1 */
	inputCtx.ep[3] = (u32)(ep0RingPa >> 32);
	inputCtx.ep[4] = 0;

	wr32(capLen_ + opCrcreLow, (u32)(cmdRing_ & ~0x3full) | (u32)crcreCrr);
	wr32(capLen_ + opCrcreHigh, (u32)(cmdRing_ >> 32));
	cmdRing[0] = { (u64)(uintptrT)&inputCtx, 0,
		       trbCtrl(cmdAddressDevice) | trbIoc |
			       (slot << trbSlotShift) };
	*(volatile u32 *)(uintptrT)doorbell_ = 0;
	if (!waitEvent(evCommandComplete, &status, &control) ||
	    (status >> 24) != ccSuccess)
		return 0;
	return slot;
}

bool Xhci::controlTransfer(u8 slot, const u8 setup[8], u8 *buf, u32 len,
			   bool in)
{
	/* EP0 ring is linear here: refuse when it would wrap. */
	if (ep0Used_ + 3 > ep0RingTrbs)
		return false;

	/* The setup packet travels inline in the TRB parameter field. */
	u64 setupParam = 0;
	for (u32 i = 0; i < 8; i++)
		setupParam |= (u64)setup[i] << (i * 8);

	u32 extra = in ? trbDir : 0;
	ep0Ring[ep0Used_].param = setupParam;
	ep0Ring[ep0Used_].status = 8;
	ep0Ring[ep0Used_].control = trbCtrl(trbSetup) | trbIdt;
	ep0Ring[ep0Used_ + 1].param = (u64)(uintptrT)buf;
	ep0Ring[ep0Used_ + 1].status = len;
	ep0Ring[ep0Used_ + 1].control = trbCtrl(trbData, extra);
	ep0Ring[ep0Used_ + 2].param = 0;
	ep0Ring[ep0Used_ + 2].status = 0;
	ep0Ring[ep0Used_ + 2].control = trbCtrl(trbStatus, trbIoc);
	ep0Used_ += 3;

	/* Doorbell for EP0 of this slot. */
	*(volatile u32 *)(uintptrT)(doorbell_ + slot * 4) = 1;

	u32 status, control;
	if (!waitEvent(evTransfer, &status, &control))
		return false;
	if ((status >> 24) != ccSuccess ||
	    ((control >> trbSlotShift) & 0xff) != slot)
		return false;
	return true;
}

bool Xhci::interruptIn(u8 slot, u8 epIndex, u16 mps, u8 *buf, u32 len,
		       u32 spin)
{
	if (!intEpReady_) {
		/* EP context: interrupt IN, running, interval 8 x 125 us,
		 * pointing at the single-TRB ring with cycle bit 1. */
		u64 ringPa = trbPa(intRing);
		intEpCtx[0] = epStateRunning | (8 << epIntervalShift);
		intEpCtx[1] = (epTypeIntIn << 3) | ((u32)mps << 16);
		intEpCtx[2] = (u32)(ringPa & ~0xfull) | 1;
		intEpCtx[3] = (u32)(ringPa >> 32);
		intEpCtx[4] = intEpCtx[5] = intEpCtx[6] = intEpCtx[7] = 0;

		wr32(capLen_ + opCrcreLow,
		     (u32)(cmdRing_ & ~0x3full) | (u32)crcreCrr);
		wr32(capLen_ + opCrcreHigh, (u32)(cmdRing_ >> 32));
		cmdRing[0] = {
			(u64)(uintptrT)intEpCtx, 0,
			trbCtrl(cmdConfigureEndpoint) | trbIoc |
				(slot << trbSlotShift)
		};
		*(volatile u32 *)(uintptrT)doorbell_ = 0;
		u32 status, control;
		bool cmdOk = waitEvent(evCommandComplete, &status, &control, spin);
		// Debug: record Configure Endpoint result
		extern u32 gDbgCfgEpResult;
		gDbgCfgEpResult = cmdOk ? ((status >> 24) == ccSuccess ? 1 : 2) : 3;
		if (!cmdOk || (status >> 24) != ccSuccess)
			return false;
		intEpReady_ = true;
		intCycle_ = true;
	}

	/* Arm one transfer: a single-TRB ring flips cycle on every wrap.
	 * Build control word manually (trbCtrl always sets cycle bit, but we
	 * need to control it via intCycle_). */
	intRing[0].param = (u64)(uintptrT)buf;
	intRing[0].status = len;
	intRing[0].control =
		(trbData << trbTypeShift) | trbDir | trbIoc |
		(intCycle_ ? trbCycle : 0);
	*(volatile u32 *)(uintptrT)(doorbell_ + slot * 4) = 1 << epIndex;

	u32 status, control;
	if (!waitEvent(evTransfer, &status, &control, spin))
		return false;
	if ((status >> 24) != ccSuccess)
		return false;
	if (((control >> trbSlotShift) & 0xff) != slot ||
	    ((control >> 16) & 0xff) != epIndex)
		return false;
	intCycle_ = !intCycle_;
	return true;
}