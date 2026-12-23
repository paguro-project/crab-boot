// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal xHCI host controller: see xhci.h. Everything is polled and every
 * DMA buffer is static, so the whole controller state fits in .bss.
 */

#include "xhci.h"

#include "mmio.h"
#include "printf.h"
#include "sysreg.h"
#include "types.h"

/* Capability registers (xHCI 5.3). */
constexpr u32 capHciVersion = 0x00; /* CAPLENGTH in bits 7:0 */
constexpr u32 capHcsParams1 = 0x04;
constexpr u32 capHcsParams2 = 0x08;
constexpr u32 capHccParams1 = 0x10;
constexpr u32 hccCsz = 1u << 2; /* 64-byte contexts */
constexpr u32 capDbOff = 0x14;
constexpr u32 capRtsOff = 0x18;

/* Operational registers, relative to CAPLENGTH (xHCI 5.4). */
constexpr u32 opUsbcmd = 0x00;
constexpr u32 opUsbsts = 0x04;
constexpr u32 opPagesize = 0x08;
constexpr u32 opCrcrLow = 0x18;
constexpr u32 opCrcrHigh = 0x1c;
constexpr u32 opDcbaapLow = 0x30;
constexpr u32 opDcbaapHigh = 0x34;
constexpr u32 opConfig = 0x38;
constexpr u32 opPortBase = 0x400; /* PORTSC of port 1, stride 0x10 */

/* USBCMD / USBSTS bits (xHCI 5.4.1, 5.4.2). */
constexpr u32 cmdRs = 1u << 0; /* run/stop */
constexpr u32 cmdHcRst = 1u << 1;
constexpr u32 stsHch = 1u << 0;  /* host controller halted */
constexpr u32 stsCnr = 1u << 11; /* controller not ready */

/* CRCR: ring cycle state (xHCI 5.4.5). */
constexpr u32 crcrRcs = 1u << 0;

/* TRB control word, DW3 (xHCI 6.4). */
constexpr u32 trbCycle = 1u << 0;
constexpr u32 trbToggleCycle = 1u << 1; /* Link TRB */
constexpr u32 trbIsp = 1u << 2;        /* interrupt on short packet */
constexpr u32 trbChain = 1u << 4;
constexpr u32 trbTdSizeShift = 17;     /* status DW2 21:17 */
constexpr u32 trbIoc = 1u << 5;
constexpr u32 trbIdt = 1u << 6; /* setup TRB: immediate data */
constexpr u32 trbTypeShift = 10;
constexpr u32 trbTypeMask = 0x3f;
constexpr u32 trbTrtShift = 16; /* setup TRB: transfer type */
constexpr u32 trbDir = 1u << 16; /* data/status TRB: 1 = IN */
constexpr u32 trbSlotShift = 24;

/* Setup TRB transfer types (xHCI 6.4.1.2.1). */
constexpr u32 trtNoData = 0;
constexpr u32 trtOut = 2;
constexpr u32 trtIn = 3;

/* TRB types (xHCI 6.4.6). */
constexpr u32 trbNormal = 1;
constexpr u32 trbSetup = 2;
constexpr u32 trbData = 3;
constexpr u32 trbStatus = 4;
constexpr u32 trbLink = 6;
constexpr u32 cmdEnableSlot = 9;
constexpr u32 cmdDisableSlot = 10;
constexpr u32 cmdAddressDevice = 11;
constexpr u32 cmdConfigureEndpoint = 12;
constexpr u32 cmdEvaluateContext = 13;
constexpr u32 cmdResetEndpoint = 14;
constexpr u32 cmdStopEndpoint = 15;
constexpr u32 cmdSetTrDequeue = 16;
constexpr u32 trbEpShift = 16; /* endpoint id (DCI) in command TRBs */

/* Endpoint context DW0 state (xHCI 6.2.3). */
constexpr u32 epStateRunning = 1;
constexpr u32 epStateHalted = 2;

/* Completion codes worth a retry (xHCI 6.4.5): transaction error,
 * babble, and no event at all. A STALL is the device's answer. */
constexpr u32 ccTimeout = 0;
constexpr u32 ccTransactionError = 4;
constexpr u32 ccBabble = 3;
constexpr u32 ctrlTries = 3;

/* Slot context (xHCI 6.2.2). */
constexpr u32 slotSpeedShift = 20;
constexpr u32 slotEntriesShift = 27;
constexpr u32 slotEntriesMask = 0x1fu << slotEntriesShift;
constexpr u32 slotRootPortShift = 16;
constexpr u32 slotRouteMask = 0xfffff;   /* DW0 19:0 */
constexpr u32 slotMtt = 1u << 25;        /* DW0 */
constexpr u32 slotHub = 1u << 26;        /* DW0 */
constexpr u32 slotNumPortsShift = 24;    /* DW1 31:24 */
constexpr u32 slotTtPortShift = 8;       /* DW2 15:8, DW2 7:0 = TT slot */
constexpr u32 slotTtThinkShift = 16;     /* DW2 17:16 */

/* Endpoint context (xHCI 6.2.3). */
constexpr u32 epIntervalShift = 16;
constexpr u32 epCerrShift = 1;
constexpr u32 epTypeShift = 3;
constexpr u32 epMpsShift = 16;
constexpr u32 epTypeControl = 4;
constexpr u32 epTypeIntIn = 7;
constexpr u32 epTypeBulkOut = 2;
constexpr u32 epTypeBulkIn = 6;
constexpr u32 epMaxBurstShift = 8;
/* Average TRB length for bulk endpoints: "a reasonable initial value"
 * is 3 KiB (xHCI 4.14.1.1). */
constexpr u32 bulkAvgTrb = 3072;
constexpr u32 epMaxEsitShift = 16;

/* Interrupter 0, relative to the runtime space (xHCI 5.5.2): the first
 * 0x20 bytes are MFINDEX and reserved. */
constexpr u32 intrBase = 0x20;
constexpr u32 intrErstsz = 0x08;
constexpr u32 intrErstbaLow = 0x10;
constexpr u32 intrErstbaHigh = 0x14;
constexpr u32 intrErdpLow = 0x18;
constexpr u32 intrErdpHigh = 0x1c;
constexpr u32 erdpEhb = 1u << 3;

/* PORTSC: port enabled (RW1C, writing 1 disables) and the RW1C change
 * bits 17-23; none of them may be written back as read (xHCI 5.4.8). */
constexpr u32 portPed = 1u << 1;
constexpr u32 portChangeBits = 0x7fu << 17;

/* Sizes: no heap, so every ring is a fixed array closed by a Link TRB. */
constexpr u32 cmdRingTrbs = 16;
constexpr u32 ep0RingTrbs = 32;
constexpr u32 intRingTrbs = 8;
constexpr u32 bulkRingTrbs = 32;
constexpr u32 eventRingTrbs = 64;
constexpr u32 maxScratchpads = 4;
constexpr u32 pageSize = 4096;
constexpr u32 devSlots = Xhci::maxDevices + 1; /* slot 0 = scratchpad */

alignas(64) static struct trb cmdRingMem[cmdRingTrbs];
alignas(64) static struct trb ep0RingMem[devSlots][ep0RingTrbs];
alignas(64) static struct trb intRingMem[Xhci::maxIntEps][intRingTrbs];
alignas(64) static struct trb bulkRingMem[Xhci::maxBulkEps][bulkRingTrbs];
alignas(64) static struct trb eventRing[eventRingTrbs];
alignas(64) static u64 dcbaa[devSlots];
/*
 * Contexts are 32 bytes, or 64 when HCCPARAMS1.CSZ is set (xHCI 6.2.1;
 * the DWC3 sets it, QEMU does not), so the buffers are sized for 64 and
 * indexed through ctxWords. Output device context: slot, then DCI 1..31.
 * Input context (xHCI 6.2.5): input control, slot, then DCI 1..31.
 */
constexpr u32 maxCtxWords = 16;
static u32 ctxWords = 8;
alignas(64) static u32 outCtx[devSlots][32 * maxCtxWords];
alignas(64) static u32 eventSegTable[4]; /* addr lo/hi, size, reserved */
alignas(64) static u32 inputMem[33 * maxCtxWords];
alignas(64) static u64 scratchpadArray[maxScratchpads];
alignas(4096) static u8 scratchpads[maxScratchpads][pageSize];

static u64 pa(const void *p)
{
	return (u64)(uintptrT)p;
}

/* Input context entry: 0 = input control, 1 = slot, 1 + dci = endpoint. */
static u32 *inCtx(u32 idx)
{
	return &inputMem[idx * ctxWords];
}
static u32 *inSlot() { return inCtx(1); }
static u32 *inEp(u32 dci) { return inCtx(1 + dci); }

/* Output context entry of a slot: 0 = slot, dci = endpoint. */
static u32 *outEntry(u8 slot, u32 idx)
{
	return &outCtx[slot][idx * ctxWords];
}

static void inputReset()
{
	for (u32 i = 0; i < sizeof(inputMem) / 4; i++)
		inputMem[i] = 0;
}

static u32 trbType(u32 type)
{
	return type << trbTypeShift;
}

static void zero(void *p, u32 len)
{
	volatile u8 *b = static_cast<volatile u8 *>(p);
	for (u32 i = 0; i < len; i++)
		b[i] = 0;
}

void trbRing::reset(struct trb *storage, u32 count)
{
	base = storage;
	n = count;
	enq = 0;
	cycle = true;
	zero(storage, count * sizeof(struct trb));
}

struct trb *trbRing::push(u64 param, u32 status, u32 control,
			  bool deferCycle)
{
	struct trb *t = &base[enq];
	bool c = deferCycle ? !cycle : cycle;

	t->param = param;
	t->status = status;
	t->control = (control & ~trbCycle) | (c ? trbCycle : 0);

	if (++enq == n - 1) {
		/* Hand the Link TRB over, then start the next lap. */
		struct trb *link = &base[enq];
		link->param = pa(base);
		link->status = 0;
		link->control = trbType(trbLink) | trbToggleCycle |
				(cycle ? trbCycle : 0);
		enq = 0;
		cycle = !cycle;
	}
	return t;
}

u32 Xhci::rd32(u32 off) const
{
	return *(const volatile u32 *)(uintptrT)(regs_ + off);
}

void Xhci::wr32(u32 off, u32 val)
{
	*(volatile u32 *)(uintptrT)(regs_ + off) = val;
}

void Xhci::ringDoorbell(u32 slot, u32 target)
{
	dmaWmb(); /* the TRBs before the doorbell */
	*(volatile u32 *)(uintptrT)(doorbell_ + slot * 4) = target;
}

static bool waitBits(u64 addr, u32 mask, u32 want, u32 ms)
{
	u64 end = timerMs() + ms;
	while ((*(const volatile u32 *)(uintptrT)addr & mask) != want)
		if (timerMs() > end)
			return false;
	return true;
}

bool Xhci::shutdown()
{
	if (!regs_)
		return true;
	u32 op = capLen_;
	wr32(op + opUsbcmd, rd32(op + opUsbcmd) & ~cmdRs);
	if (!waitBits(regs_ + op + opUsbsts, stsHch, stsHch, 100))
		return false;
	wr32(op + opUsbcmd, cmdHcRst);
	return waitBits(regs_ + op + opUsbcmd, cmdHcRst, 0, 1000) &&
	       waitBits(regs_ + op + opUsbsts, stsCnr, 0, 1000);
}

bool Xhci::init(u64 regs)
{
	regs_ = regs;

	capLen_ = rd32(capHciVersion) & 0xff;
	u32 hcs1 = rd32(capHcsParams1);
	slotCount_ = hcs1 & 0xff;
	maxPorts_ = (hcs1 >> 24) & 0xff;
	doorbell_ = regs + (rd32(capDbOff) & ~3u);
	rtOff_ = rd32(capRtsOff) & ~0x1fu;

	if (capLen_ < 0x20 || maxPorts_ == 0 || maxPorts_ > 16 ||
	    slotCount_ == 0) {
		printf("xhci: implausible caps (caplen %u ports %u slots %u)\n",
		       capLen_, maxPorts_, slotCount_);
		return false;
	}
	if (slotCount_ > maxDevices)
		slotCount_ = maxDevices;

	u32 hcc1 = rd32(capHccParams1);
	ctxWords = (hcc1 & hccCsz) ? 16 : 8;
	printf("xhci: hccparams1 0x%08x, %u-byte contexts\n", hcc1,
	       ctxWords * 4);

	u32 op = capLen_;

	/* HCRST is only defined on a halted controller (xHCI 4.2). */
	wr32(op + opUsbcmd, rd32(op + opUsbcmd) & ~cmdRs);
	if (!waitBits(regs_ + op + opUsbsts, stsHch, stsHch, 100)) {
		printf("xhci: controller did not halt\n");
		return false;
	}
	wr32(op + opUsbcmd, cmdHcRst);
	if (!waitBits(regs_ + op + opUsbcmd, cmdHcRst, 0, 1000) ||
	    !waitBits(regs_ + op + opUsbsts, stsCnr, 0, 1000)) {
		printf("xhci: reset did not complete\n");
		return false;
	}

	/* Scratchpad buffers the controller asks for (xHCI 4.20). */
	u32 hcs2 = rd32(capHcsParams2);
	u32 nScratch = (((hcs2 >> 21) & 0x1f) << 5) | ((hcs2 >> 27) & 0x1f);
	if (nScratch > maxScratchpads || !(rd32(op + opPagesize) & 1)) {
		printf("xhci: needs %u scratchpads / page size 0x%x, "
		       "unsupported\n", nScratch, rd32(op + opPagesize));
		return false;
	}
	for (u32 i = 0; i < nScratch; i++)
		scratchpadArray[i] = pa(scratchpads[i]);

	/* Enable only the slots we have contexts and EP0 rings for. */
	wr32(op + opConfig, slotCount_);
	dcbaa[0] = nScratch ? pa(scratchpadArray) : 0;
	for (u32 i = 1; i < devSlots; i++)
		dcbaa[i] = pa(outCtx[i]);
	wr32(op + opDcbaapLow, (u32)pa(dcbaa));
	wr32(op + opDcbaapHigh, (u32)(pa(dcbaa) >> 32));

	/* Command ring: closed by a Link TRB, RCS = 1. */
	cmdRing_.reset(cmdRingMem, cmdRingTrbs);
	wr32(op + opCrcrLow, (u32)pa(cmdRingMem) | crcrRcs);
	wr32(op + opCrcrHigh, (u32)(pa(cmdRingMem) >> 32));

	/* Event ring: one segment (xHCI 4.9.4). ERSTBA last, it arms it. */
	zero(eventRing, sizeof(eventRing));
	evIdx_ = 0;
	evCycle_ = true;
	eventSegTable[0] = (u32)pa(eventRing);
	eventSegTable[1] = (u32)(pa(eventRing) >> 32);
	eventSegTable[2] = eventRingTrbs;
	eventSegTable[3] = 0;
	wr32(rtOff_ + intrBase + intrErstsz, 1);
	wr32(rtOff_ + intrBase + intrErdpLow, (u32)pa(eventRing));
	wr32(rtOff_ + intrBase + intrErdpHigh, (u32)(pa(eventRing) >> 32));
	wr32(rtOff_ + intrBase + intrErstbaLow, (u32)pa(eventSegTable));
	wr32(rtOff_ + intrBase + intrErstbaHigh,
	     (u32)(pa(eventSegTable) >> 32));

	wr32(op + opUsbcmd, cmdRs);
	if (!waitBits(regs_ + op + opUsbsts, stsHch, 0, 100)) {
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
	if (rd32(off) & portPp)
		return true;
	/* Never write back PED or the RW1C change bits. */
	wr32(off, portPp);
	return waitBits(regs_ + off, portPp, portPp, 20);
}

bool Xhci::resetPort(u32 port)
{
	u32 off = capLen_ + opPortBase + (port - 1) * 0x10;
	u32 sc = rd32(off);

	wr32(off, (sc & ~(portPed | portChangeBits)) | portPr);
	/* PR clears and PRC sets when the reset completes (xHCI 4.19.5). */
	if (!waitBits(regs_ + off, portPr, 0, 500))
		return false;
	sc = rd32(off);
	wr32(off, (sc & ~(portPed | portChangeBits)) | (sc & portChangeBits));
	return (sc & (portCcs | portPed)) == (portCcs | portPed);
}

void Xhci::clearPortChange(u32 port, u32 bits)
{
	u32 off = capLen_ + opPortBase + (port - 1) * 0x10;
	u32 sc = rd32(off);
	wr32(off, (sc & ~(portPed | portChangeBits)) | (bits & portChangeBits));
}

bool Xhci::handleEvent()
{
	const struct trb *t = &eventRing[evIdx_];
	u32 control = *(const volatile u32 *)&t->control;

	if ((control & trbCycle) != (evCycle_ ? 1u : 0u))
		return false;
	dmaRmb(); /* the rest of the event after its cycle bit */

	u32 status = t->status;
	u32 type = (control >> trbTypeShift) & trbTypeMask;
	u8 slot = (u8)(control >> trbSlotShift);
	u32 cc = status >> 24;

	if (type == evCommandComplete) {
		cmdDone_ = true;
		cmdCc_ = cc;
		cmdSlot_ = slot;
	} else if (type == evTransfer) {
		u32 dci = (control >> 16) & 0x1f;
		bool intHit = false;
		for (u32 i = 0; i < intCount_ && !intHit; i++) {
			struct intEp &ie = intEps_[i];
			if (slot == ie.slot && dci == ie.dci) {
				ie.done = true;
				ie.cc = cc;
				intHit = true;
			}
		}
		if (!intHit && bulkEvent(slot, dci, t->param, cc,
					 status & 0xffffff))
			intHit = true;
		if (!intHit && dci == 1) {
			ctrlDone_ = true;
			ctrlCc_ = cc;
		}
	}
	/* Port status change events need no action: ports are polled. */

	if (++evIdx_ == eventRingTrbs) {
		evIdx_ = 0;
		evCycle_ = !evCycle_;
	}
	u64 erdp = pa(&eventRing[evIdx_]);
	wr32(rtOff_ + intrBase + intrErdpLow, (u32)erdp | erdpEhb);
	wr32(rtOff_ + intrBase + intrErdpHigh, (u32)(erdp >> 32));
	return true;
}

bool Xhci::waitFor(const bool &done, u32 ms)
{
	u64 end = timerMs() + ms;
	while (!done) {
		if (!handleEvent() && timerMs() > end)
			return false;
	}
	return true;
}

u32 Xhci::command(u64 param, u32 control, u8 *slotOut)
{
	cmdDone_ = false;
	cmdRing_.push(param, 0, control);
	ringDoorbell(0, 0);
	if (!waitFor(cmdDone_, 500))
		return 0;
	if (slotOut)
		*slotOut = cmdSlot_;
	return cmdCc_;
}

/* Default EP0 max packet size per speed until the device descriptor says
 * otherwise (USB 2.0 5.5.3, USB 3.2 9.6.1). */
static u32 ep0Mps(u32 speed)
{
	switch (speed) {
	case speedHigh: return 64;
	case speedSuper: return 512;
	default: return 8;
	}
}

u8 Xhci::addressDevice(u32 port)
{
	struct usbAttach at;
	at.rootPort = port;
	return addressDevice(at);
}

u8 Xhci::addressDevice(const struct usbAttach &at)
{
	u8 slot = 0;
	u32 cc = command(0, trbType(cmdEnableSlot), &slot);
	if (cc != ccSuccess || !slot || slot > maxDevices) {
		/* cc 0 = no completion event (the command ring never ran). */
		printf("xhci: enable slot: cc %u slot %u usbsts 0x%08x\n", cc,
		       slot, rd32(capLen_ + opUsbsts));
		return 0;
	}

	u32 speed = at.speed ? at.speed
			     : (portStatus(at.rootPort) & portSpeedMask) >>
				       portSpeedShift;
	portSpeed_[slot] = (u8)speed;
	ep0Ring_[slot].reset(ep0RingMem[slot], ep0RingTrbs);
	zero(outCtx[slot], sizeof(outCtx[slot]));

	/* Slot context: route, speed, one context entry (EP0), root port,
	 * and the TT for a low/full-speed device behind a high-speed hub. */
	inputReset();
	inCtx(0)[1] = (1u << 0) | (1u << 1); /* add slot + EP0 */
	u32 *sl = inSlot();
	sl[0] = (1u << slotEntriesShift) |
			   (speed << slotSpeedShift) | (at.route & slotRouteMask);
	sl[1] = at.rootPort << slotRootPortShift;
	sl[2] = at.ttSlot | ((u32)at.ttPort << slotTtPortShift);
	u32 *ep0 = inEp(1);
	ep0[1] = (3u << epCerrShift) | (epTypeControl << epTypeShift) |
		 (ep0Mps(speed) << epMpsShift);
	ep0[2] = (u32)pa(ep0RingMem[slot]) | 1; /* DCS = 1 */
	ep0[3] = (u32)(pa(ep0RingMem[slot]) >> 32);
	ep0[4] = 8; /* average TRB length, xHCI 4.14.1.1 */

	cc = command(pa(inputMem),
		     trbType(cmdAddressDevice) | ((u32)slot << trbSlotShift));
	if (cc != ccSuccess) {
		printf("xhci: address device slot %u speed %u: cc %u usbsts "
		       "0x%08x\n",
		       slot, speed, cc, rd32(capLen_ + opUsbsts));
		disableSlot(slot);
		return 0;
	}
	/* SET_ADDRESS recovery interval: 2 ms (USB 2.0 9.2.6.3); 10 ms
	 * leaves margin for slow hubs. */
	u64 end = timerMs() + 10;
	while (timerMs() < end) {
	}
	return slot;
}

bool Xhci::disableSlot(u8 slot)
{
	if (!slot || slot > maxDevices)
		return false;
	ep0Ring_[slot].base = nullptr;
	slotCtxHi_[slot] = 0;
	/* Its endpoints go back to the free pool; handles held by callers
	 * become invalid (the transfer calls check the slot). */
	for (u32 i = 0; i < intCount_; i++)
		if (intEps_[i].slot == slot)
			intEps_[i].slot = 0;
	for (u32 i = 0; i < bulkCount_; i++)
		if (bulkEps_[i].slot == slot)
			bulkEps_[i].slot = 0;
	return command(0, trbType(cmdDisableSlot) |
				  ((u32)slot << trbSlotShift)) == ccSuccess;
}

bool Xhci::setEp0Mps(u8 slot, u16 mps)
{
	if (!slot || slot > maxDevices || !mps)
		return false;
	inputReset();
	inCtx(0)[1] = 1u << 1; /* EP0 only */
	u32 *ep0 = inEp(1);
	for (u32 i = 0; i < 8; i++)
		ep0[i] = outEntry(slot, 1)[i];
	ep0[1] = (ep0[1] & ~(0xffffu << epMpsShift)) | ((u32)mps << epMpsShift);
	return command(pa(inputMem), trbType(cmdEvaluateContext) |
					      ((u32)slot << trbSlotShift)) ==
	       ccSuccess;
}

bool Xhci::configureHub(u8 slot, u8 ports, bool mtt, u8 ttThink)
{
	if (!slot || slot > maxDevices)
		return false;
	inputReset();
	inCtx(0)[1] = 1u << 0; /* slot context only */
	u32 *sl = inSlot();
	for (u32 i = 0; i < 8; i++)
		sl[i] = outEntry(slot, 0)[i];
	sl[0] = (sl[0] & ~slotMtt) | slotHub | (mtt ? slotMtt : 0);
	sl[1] = (sl[1] & ~(0xffu << slotNumPortsShift)) |
		((u32)ports << slotNumPortsShift);
	if (portSpeed_[slot] == speedHigh)
		sl[2] = (sl[2] & ~(3u << slotTtThinkShift)) |
			((u32)(ttThink & 3) << slotTtThinkShift);
	return command(pa(inputMem), trbType(cmdConfigureEndpoint) |
					      ((u32)slot << trbSlotShift)) ==
	       ccSuccess;
}

u32 Xhci::controlOnce(u8 slot, const u8 setup[8], u8 *buf, u32 len,
			 bool in)
{
	struct trbRing &r = ep0Ring_[slot];

	/* The setup packet travels inline in the parameter field. */
	u64 setupParam = 0;
	for (u32 i = 0; i < 8; i++)
		setupParam |= (u64)setup[i] << (i * 8);

	u32 trt = !len ? trtNoData : (in ? trtIn : trtOut);
	/* The Setup TRB gets its cycle bit last, so the controller cannot
	 * start a half-written TD. */
	struct trb *first =
		r.push(setupParam, 8,
		       trbType(trbSetup) | trbIdt | (trt << trbTrtShift), true);
	if (len)
		r.push(pa(buf), len, trbType(trbData) | (in ? trbDir : 0));
	/* Status stage runs opposite to the data stage, IN when there is
	 * none (USB 2.0 8.5.3). */
	bool statusIn = !len || !in;
	r.push(0, 0, trbType(trbStatus) | trbIoc | (statusIn ? trbDir : 0));

	ctrlDone_ = false;
	dmaWmb(); /* the whole TD before its first cycle bit */
	first->control ^= trbCycle;
	ringDoorbell(slot, 1); /* DCI 1 = EP0 */

	if (!waitFor(ctrlDone_, 500))
		return ccTimeout;
	return ctrlCc_;
}

bool Xhci::recoverEp0(u8 slot)
{
	u32 state = outEntry(slot, 1)[0] & 7;
	u32 sel = ((u32)slot << trbSlotShift) | (1u << trbEpShift);
	if (state == epStateHalted)
		command(0, trbType(cmdResetEndpoint) | sel);
	else if (state == epStateRunning)
		command(0, trbType(cmdStopEndpoint) | sel);
	/* Skip whatever is left of the failed TD: dequeue = enqueue. */
	const struct trbRing &r = ep0Ring_[slot];
	u64 deq = pa(&r.base[r.enq]) | (r.cycle ? 1 : 0);
	return command(deq, trbType(cmdSetTrDequeue) | sel) == ccSuccess;
}

bool Xhci::controlTransfer(u8 slot, const u8 setup[8], u8 *buf, u32 len,
			   bool in)
{
	if (!slot || slot > maxDevices || !ep0Ring_[slot].base)
		return false;

	for (u32 t = 1;; t++) {
		u32 cc = controlOnce(slot, setup, buf, len, in);
		if (cc == ccSuccess || cc == ccShortPacket)
			return true;
		u32 state = outEntry(slot, 1)[0] & 7;
		printf("xhci: slot %u req %02x/%02x: cc %u, ep0 state %u, "
		       "usbsts 0x%08x (try %u)\n",
		       slot, setup[0], setup[1], cc, state,
		       rd32(capLen_ + opUsbsts), t);
		bool ok = recoverEp0(slot);
		if (!ok || t == ctrlTries ||
		    (cc != ccTimeout && cc != ccTransactionError &&
		     cc != ccBabble))
			return false;
		u64 end = timerMs() + 10;
		while (timerMs() < end) {
		}
	}
}

/* Endpoint context Interval: period = 2^Interval x 125 us (xHCI 6.2.3.6).
 * Full/low speed bInterval counts 1 ms frames, high/super speed is
 * already an exponent plus one. */
static u32 xhciInterval(u32 speed, u8 bInterval)
{
	if (speed == speedHigh || speed == speedSuper) {
		u32 e = bInterval ? bInterval - 1u : 0u;
		return e > 15 ? 15 : e;
	}
	u32 frames = bInterval ? bInterval : 1;
	u32 e = 3; /* 8 x 125 us = 1 ms */
	while (e < 10 && (1u << (e + 1)) <= frames * 8)
		e++;
	return e;
}

/* Verbose marker for interrupt endpoint completion errors, so a stalled
 * endpoint is visible on the console; a device that never reports stays
 * silent here (the arm itself is announced by configureInterruptIn). */
static u8 intErrPrints = 0;

s32 Xhci::configureInterruptIn(u8 slot, u8 epNum, u16 mps, u8 bInterval)
{
	if (!slot || slot > maxDevices || !epNum || epNum > 15)
		return -1;
	/* First free entry: disableSlot gives back a gone device's. */
	u32 idx = 0;
	while (idx < maxIntEps && intEps_[idx].slot)
		idx++;
	if (idx >= maxIntEps)
		return -1;
	u8 dci = (u8)(epNum * 2 + 1); /* IN endpoints have odd DCIs */
	struct intEp &ie = intEps_[idx];
	struct trb *ringMem = intRingMem[idx];

	ie.ring.reset(ringMem, intRingTrbs);

	inputReset();
	inCtx(0)[1] = (1u << 0) | (1u << dci); /* slot + the endpoint */
	/* Slot context from the output context, with enough entries. The
	 * output slot context is the Address Device snapshot: a second
	 * endpoint of the same slot must not shrink the context array the
	 * first endpoint already grew. */
	u32 *sl = inSlot();
	for (u32 i = 0; i < 8; i++)
		sl[i] = outEntry(slot, 0)[i];
	u32 entries = (sl[0] & slotEntriesMask) >> slotEntriesShift;
	if (slotCtxHi_[slot] > entries)
		entries = slotCtxHi_[slot];
	if (entries < dci)
		entries = dci;
	slotCtxHi_[slot] = (u8)entries;
	sl[0] = (sl[0] & ~slotEntriesMask) |
		(entries << slotEntriesShift);

	u32 *ep = inEp(dci);
	ep[0] = xhciInterval(portSpeed_[slot], bInterval) << epIntervalShift;
	ep[1] = (3u << epCerrShift) | (epTypeIntIn << epTypeShift) |
		((u32)mps << epMpsShift);
	ep[2] = (u32)pa(ringMem) | 1; /* DCS = 1 */
	ep[3] = (u32)(pa(ringMem) >> 32);
	ep[4] = mps | ((u32)mps << epMaxEsitShift); /* avg TRB, max ESIT */

	u32 cc = command(pa(inputMem), trbType(cmdConfigureEndpoint) |
						 ((u32)slot << trbSlotShift));
	if (cc != ccSuccess) {
		printf("xhci: Configure Endpoint failed, cc %u\n", cc);
		return -1;
	}
	printf("xhci: int-in slot %u ep %u -> dci %u, mps %u, interval %u, "
	       "ctx entries %u\n",
	       slot, epNum, dci, mps, bInterval, entries);
	ie.slot = slot;
	ie.dci = dci;
	ie.armed = false;
	ie.done = false;
	if (idx >= intCount_)
		intCount_ = idx + 1;
	return (s32)idx;
}

bool Xhci::pollInterruptIn(s32 ep, u8 *buf, u32 len)
{
	if (ep < 0 || (u32)ep >= intCount_ || !intEps_[ep].slot)
		return false;
	struct intEp &ie = intEps_[ep];

	if (!ie.armed) {
		ie.done = false;
		ie.ring.push(pa(buf), len,
			     trbType(trbNormal) | trbIsp | trbIoc);
		ringDoorbell(ie.slot, ie.dci);
		ie.armed = true;
	}

	while (handleEvent())
		;
	if (!ie.done)
		return false;
	ie.armed = false;
	if (ie.cc != ccSuccess && ie.cc != ccShortPacket && intErrPrints < 8) {
		intErrPrints++;
		printf("xhci: int-in slot %u dci %u completed, cc %u\n",
		       ie.slot, ie.dci, ie.cc);
	}
	return ie.cc == ccSuccess || ie.cc == ccShortPacket;
}

/*
 * Bulk endpoints (USB 2.0 5.8, xHCI 4.14). The endpoint context is set
 * up like the interrupt one above; a transfer is one TD of Normal TRBs
 * chained with CH, each interrupting on a short packet (ISP) and the
 * last on completion (IOC). TD Size counts the max-size packets still
 * to come after each TRB (xHCI 4.11.2.4), as linux xhci-ring.c
 * xhci_td_remainder computes it.
 */
s32 Xhci::configureBulk(u8 slot, u8 epAddr, u16 mps, u8 maxBurst)
{
	u8 num = epAddr & 0x0f;
	bool in = epAddr & 0x80;
	if (!slot || slot > maxDevices || !num || !mps)
		return -1;
	u32 idx = 0;
	while (idx < maxBulkEps && bulkEps_[idx].slot)
		idx++;
	if (idx >= maxBulkEps)
		return -1;
	u8 dci = (u8)(num * 2 + (in ? 1 : 0));
	struct bulkEp &be = bulkEps_[idx];
	struct trb *ringMem = bulkRingMem[idx];

	be.ring.reset(ringMem, bulkRingTrbs);

	inputReset();
	inCtx(0)[1] = (1u << 0) | (1u << dci);
	u32 *sl = inSlot();
	for (u32 i = 0; i < 8; i++)
		sl[i] = outEntry(slot, 0)[i];
	u32 entries = (sl[0] & slotEntriesMask) >> slotEntriesShift;
	if (slotCtxHi_[slot] > entries)
		entries = slotCtxHi_[slot];
	if (entries < dci)
		entries = dci;
	slotCtxHi_[slot] = (u8)entries;
	sl[0] = (sl[0] & ~slotEntriesMask) | (entries << slotEntriesShift);

	u32 *ep = inEp(dci);
	ep[0] = 0; /* no interval, no streams */
	ep[1] = (3u << epCerrShift) |
		((in ? epTypeBulkIn : epTypeBulkOut) << epTypeShift) |
		((u32)maxBurst << epMaxBurstShift) | ((u32)mps << epMpsShift);
	ep[2] = (u32)pa(ringMem) | 1; /* DCS = 1 */
	ep[3] = (u32)(pa(ringMem) >> 32);
	ep[4] = bulkAvgTrb; /* max ESIT payload 0: not periodic */

	u32 cc = command(pa(inputMem), trbType(cmdConfigureEndpoint) |
						 ((u32)slot << trbSlotShift));
	if (cc != ccSuccess) {
		printf("xhci: Configure Endpoint (bulk) failed, cc %u\n", cc);
		return -1;
	}
	printf("xhci: bulk-%s slot %u ep 0x%02x -> dci %u, mps %u, burst %u\n",
	       in ? "in" : "out", slot, epAddr, dci, mps, maxBurst);
	be.slot = slot;
	be.dci = dci;
	be.addr = epAddr;
	be.nTrb = 0;
	be.done = false;
	if (idx >= bulkCount_)
		bulkCount_ = idx + 1;
	return (s32)idx;
}

u8 Xhci::bulkAddr(s32 ep) const
{
	return ep >= 0 && (u32)ep < bulkCount_ && bulkEps_[ep].slot
		       ? bulkEps_[ep].addr
		       : 0;
}

bool Xhci::bulkEvent(u8 slot, u32 dci, u64 trbPa, u32 cc, u32 residue)
{
	for (u32 i = 0; i < bulkCount_; i++) {
		struct bulkEp &be = bulkEps_[i];
		if (be.slot != slot || be.dci != dci)
			continue;
		/* Bytes of the TD up to the TRB the event names; an event
		 * for none of them belongs to an earlier TD. */
		u32 moved = 0;
		for (u32 k = 0; k < be.nTrb; k++) {
			if (be.trbPa[k] == trbPa) {
				u32 len = be.trbLen[k];
				be.actual = moved +
					    (residue < len ? len - residue : 0);
				be.cc = cc;
				be.done = true;
				return true;
			}
			moved += be.trbLen[k];
		}
		return true; /* stale event of this endpoint: dropped */
	}
	return false;
}

bool Xhci::resetBulk(s32 ep)
{
	if (ep < 0 || (u32)ep >= bulkCount_ || !bulkEps_[ep].slot)
		return false;
	struct bulkEp &be = bulkEps_[ep];
	u32 state = outEntry(be.slot, be.dci)[0] & 7;
	u32 sel = ((u32)be.slot << trbSlotShift) | ((u32)be.dci << trbEpShift);
	if (state == epStateHalted)
		command(0, trbType(cmdResetEndpoint) | sel);
	else if (state == epStateRunning)
		command(0, trbType(cmdStopEndpoint) | sel);
	/* Drop whatever is left of the failed TD: dequeue = enqueue. */
	u64 deq = pa(&be.ring.base[be.ring.enq]) | (be.ring.cycle ? 1 : 0);
	be.nTrb = 0;
	return command(deq, trbType(cmdSetTrDequeue) | sel) == ccSuccess;
}

u32 Xhci::bulkTransfer(s32 ep, u8 *buf, u32 len, u32 ms, u32 *actual)
{
	*actual = 0;
	if (ep < 0 || (u32)ep >= bulkCount_ || !bulkEps_[ep].slot || !len ||
	    len > maxBulkBytes)
		return ccTimeout;
	struct bulkEp &be = bulkEps_[ep];
	bool in = be.addr & 0x80;
	u32 mps = (outEntry(be.slot, be.dci)[1] >> epMpsShift) & 0xffff;
	if (!mps)
		mps = 512;
	u32 totalPackets = (len + mps - 1) / mps;

	/* Split at 64 KiB boundaries. */
	u64 addr = pa(buf);
	u32 left = len, sent = 0, n = 0;
	struct trb *first = nullptr;
	while (left && n < tdMax) {
		u32 room = (u32)(0x10000 - (addr & 0xffff));
		u32 chunk = left < room ? left : room;
		sent += chunk;
		left -= chunk;
		u32 packetsDone = (sent + mps - 1) / mps;
		u32 tdSize = left ? totalPackets - packetsDone : 0;
		if (tdSize > 31)
			tdSize = 31;
		u32 control = trbType(trbNormal) | trbIsp |
			      (left ? trbChain : trbIoc);
		/* The first TRB gets its cycle bit last (see controlOnce). */
		struct trb *t = be.ring.push(addr, chunk |
						(tdSize << trbTdSizeShift),
					     control, n == 0);
		if (!first)
			first = t;
		be.trbPa[n] = pa(t);
		be.trbLen[n] = chunk;
		n++;
		addr += chunk;
	}
	be.nTrb = n;
	be.done = false;
	be.actual = 0;
	dmaWmb(); /* the whole TD before its first cycle bit */
	first->control ^= trbCycle;
	ringDoorbell(be.slot, be.dci);

	if (!waitFor(be.done, ms)) {
		printf("xhci: bulk-%s ep 0x%02x: timeout after %u ms\n",
		       in ? "in" : "out", be.addr, ms);
		resetBulk(ep);
		return ccTimeout;
	}
	*actual = be.actual;
	u32 cc = be.cc;
	be.nTrb = 0;
	if (cc != ccSuccess && cc != ccShortPacket)
		resetBulk(ep);
	return cc;
}
