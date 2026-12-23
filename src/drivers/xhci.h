// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal xHCI host controller (roadmap R1): capability read, HC reset,
 * event/command rings, port power and reset, slot addressing, EP0 control
 * transfers and one interrupt IN endpoint. Polled, no interrupts, no heap:
 * every DMA buffer is a static array (PA == VA with the MMU off).
 *
 * Register, context and TRB layouts follow the xHCI specification
 * (rev. 1.2); section numbers are cited next to each field.
 */

#pragma once

#include "types.h"

/* PORTSC bits (xHCI 5.4.8). */
constexpr u32 portCcs = 1u << 0;  /* current connect status */
constexpr u32 portPr = 1u << 4;   /* port reset */
constexpr u32 portPp = 1u << 9;   /* port power */
constexpr u32 portSpeedShift = 10;
constexpr u32 portSpeedMask = 0xf << portSpeedShift;
constexpr u32 portLws = 1u << 16; /* local write status */
constexpr u32 portCsc = 1u << 17; /* connect status change */
constexpr u32 portPrc = 1u << 21; /* port reset change */

/* Port speed IDs (xHCI 7.2.2.1.1, default PSI values). */
constexpr u32 speedFull = 1;
constexpr u32 speedLow = 2;
constexpr u32 speedHigh = 3;
constexpr u32 speedSuper = 4;

/* Event TRB types (xHCI 6.4.6). */
constexpr u32 evTransfer = 32;
constexpr u32 evCommandComplete = 33;
constexpr u32 evPortStatusChange = 34;

/* Completion codes (xHCI 6.4.5): success is 1, not 0. */
constexpr u32 ccSuccess = 1;
constexpr u32 ccShortPacket = 13;
constexpr u32 ccStall = 6;

/* Transfer Request Block: DW0/DW1 parameter, DW2 status, DW3 control. */
struct trb {
	u64 param;
	u32 status;
	u32 control;
};

/*
 * Producer side of a single-segment ring closed by a Link TRB with
 * Toggle Cycle (xHCI 4.9.2): `n` TRBs of storage, the last one is the
 * Link TRB, so n - 1 are usable per lap.
 */
struct trbRing {
	struct trb *base = nullptr;
	u32 n = 0;
	u32 enq = 0;
	bool cycle = true;

	void reset(struct trb *storage, u32 count);
	/* Writes one TRB at the enqueue pointer with the producer cycle bit
	 * (unless `deferCycle`, see Xhci::controlTransfer) and advances,
	 * following the Link TRB. Returns the written slot. */
	struct trb *push(u64 param, u32 status, u32 control,
			 bool deferCycle = false);
};

/*
 * Where a device sits in the USB tree (xHCI 6.2.2 slot context): the root
 * port it hangs off, the route string (one 4-bit downstream port number
 * per hub tier, USB 3.2 10.1.3.3; 0 for a device on a root port), its
 * speed, and for a low/full-speed device behind a high-speed hub the
 * transaction translator (hub slot id and the hub port it is on).
 */
struct usbAttach {
	u32 rootPort = 0;
	u32 route = 0;
	u32 speed = 0; /* PSI value; 0 = read it from the root PORTSC */
	u8 ttSlot = 0;
	u8 ttPort = 0;
};

class Xhci {
public:
	/* Most slots crab-boot drives: each gets its own EP0 ring. */
	/* USB-C hubs carry internal hubs, card readers, network and
	 * more: each takes a slot before the drive gets one. */
	static constexpr u32 maxDevices = 16;

	/* Reads the capabilities, resets the controller and sets up the event
	 * ring, the device context base address array and the command ring.
	 * `regs` is the physical base of the xHCI register window. */
	bool init(u64 regs);
	/* Before handing the machine over (Linux): stop the schedule and
	 * reset the controller, so nothing is DMAed into crab-boot's rings
	 * once that memory belongs to the kernel (xHCI 4.2, 5.4.1). */
	bool shutdown();

	u32 maxPorts() const { return maxPorts_; }
	u32 slotCount() const { return slotCount_; }

	u32 portStatus(u32 port) const;
	bool setPortPower(u32 port);
	/* Drives PORTSC.PR and waits for the reset to finish. */
	bool resetPort(u32 port);
	/* Clears the PORTSC change bits in `bits` (RW1C), e.g. portCsc. */
	void clearPortChange(u32 port, u32 bits);

	/* Enables a slot for the device on root port `port` and addresses
	 * it. Returns the slot id, 0 on failure. */
	u8 addressDevice(u32 port);
	/* Same, for a device anywhere in the tree (behind hubs). */
	u8 addressDevice(const struct usbAttach &at);
	/* Releases a slot (Disable Slot, xHCI 4.6.4) and its interrupt and
	 * bulk endpoints: after a failed enumeration, or when the device
	 * was unplugged. */
	bool disableSlot(u8 slot);
	/* Speed (PSI value) of an addressed slot. */
	u32 slotSpeed(u8 slot) const
	{
		return slot && slot <= maxDevices ? portSpeed_[slot] : 0;
	}
	/*
	 * Updates EP0's max packet size once bMaxPacketSize0 is known
	 * (Evaluate Context, xHCI 4.6.7): low/full-speed devices start at
	 * 8 and may use up to 64.
	 */
	bool setEp0Mps(u8 slot, u16 mps);
	/*
	 * Marks `slot` as a hub with `ports` downstream ports (Configure
	 * Endpoint with only the slot context, as linux xhci.c
	 * xhci_update_hub_device does): Hub, MTT, Number of Ports and the
	 * TT think time (hub descriptor wHubCharacteristics bits 6:5).
	 */
	bool configureHub(u8 slot, u8 ports, bool mtt, u8 ttThink);

	/* EP0 control transfer: `setup` is the 8-byte setup packet; the data
	 * stage moves `len` bytes to/from `buf` (none when len is 0). */
	bool controlTransfer(u8 slot, const u8 setup[8], u8 *buf, u32 len,
			     bool in);

	/* Interrupt IN endpoints crab-boot drives (keyboard, mouse...). */
	static constexpr u32 maxIntEps = 4;

	/*
	 * Adds interrupt IN endpoint `epNum` (1..15) of `slot` with a
	 * Configure Endpoint command. `bInterval` is the endpoint
	 * descriptor's field, converted per the device speed (xHCI 6.2.3.6).
	 * Several endpoints of one slot may be added one after another:
	 * each command only sets its own Add flag, so the ones already
	 * running are kept (xHCI 4.6.6). Returns the handle for
	 * pollInterruptIn, or -1.
	 */
	s32 configureInterruptIn(u8 slot, u8 epNum, u16 mps, u8 bInterval);

	/*
	 * Non-blocking report read on interrupt endpoint `ep` (a handle from
	 * configureInterruptIn): keeps one transfer of `len` bytes into `buf`
	 * armed (the device NAKs until it has a report) and returns true once
	 * it completes, then re-arms on the next call. `buf` must stay valid
	 * while armed.
	 */
	bool pollInterruptIn(s32 ep, u8 *buf, u32 len);

	/* Bulk endpoints crab-boot drives (USB mass storage: one IN and one
	 * OUT per drive). */
	static constexpr u32 maxBulkEps = 4;
	/* Largest single bulkTransfer. A TRB buffer may not cross a 64 KiB
	 * boundary (xHCI 6.4.1.1), so one transfer takes up to two TRBs. */
	static constexpr u32 maxBulkBytes = 64 * 1024;
	/*
	 * Adds bulk endpoint `epAddr` (bEndpointAddress: number in bits
	 * 3:0, bit 7 set for IN) of `slot` with a Configure Endpoint
	 * command, like configureInterruptIn. `maxBurst` is the SuperSpeed
	 * companion descriptor's bMaxBurst (0 below SuperSpeed). Returns
	 * the handle for bulkTransfer, or -1.
	 */
	s32 configureBulk(u8 slot, u8 epAddr, u16 mps, u8 maxBurst);
	/*
	 * One bulk transfer of `len` bytes (at most maxBulkBytes) to or
	 * from `buf`, waiting up to `ms`. Returns the completion code
	 * (ccSuccess, ccShortPacket, ccStall, ..., 0 on timeout) and the
	 * bytes moved in `*actual`. After a stall or a timeout the
	 * endpoint is reset on the xHC side (resetBulk); the device side
	 * needs CLEAR_FEATURE(ENDPOINT_HALT) from the caller.
	 */
	u32 bulkTransfer(s32 ep, u8 *buf, u32 len, u32 ms, u32 *actual);
	/* Gets a halted or stuck bulk endpoint back to Running with an
	 * empty ring (Reset/Stop Endpoint, Set TR Dequeue Pointer). */
	bool resetBulk(s32 ep);
	/* bEndpointAddress of a bulk handle, 0 if invalid. */
	u8 bulkAddr(s32 ep) const;

private:
	u32 rd32(u32 off) const;
	void wr32(u32 off, u32 val);
	void ringDoorbell(u32 slot, u32 target);

	/* Issues a command TRB and waits for its completion event. Returns
	 * the completion code (0 on timeout); `slotOut` gets the slot id. */
	u32 command(u64 param, u32 control, u8 *slotOut = nullptr);

	/* One pass over the event ring: consumes a single event if present,
	 * records it, and returns true. */
	bool handleEvent();
	/* Polls handleEvent until `done` turns true or `ms` elapse. */
	bool waitFor(const bool &done, u32 ms);
	/* One control TD on EP0; returns the completion code, 0 on
	 * timeout. */
	u32 controlOnce(u8 slot, const u8 setup[8], u8 *buf, u32 len, bool in);
	/* Gets a halted or stuck EP0 back to Running at the enqueue
	 * pointer (xHCI 4.6.8, 4.6.9, 4.6.10). */
	bool recoverEp0(u8 slot);

	u64 regs_ = 0;
	u32 capLen_ = 0;
	u32 maxPorts_ = 0;
	u32 slotCount_ = 0;
	u64 doorbell_ = 0; /* doorbell array, absolute */
	u32 rtOff_ = 0;    /* runtime register space, offset from regs_ */

	struct trbRing cmdRing_;
	u32 evIdx_ = 0;       /* event ring dequeue index */
	bool evCycle_ = true; /* event ring consumer cycle state */

	/* Latest command completion. */
	bool cmdDone_ = false;
	u32 cmdCc_ = 0;
	u8 cmdSlot_ = 0;

	/* EP0 transfers: one outstanding per controller (polled). */
	struct trbRing ep0Ring_[maxDevices + 1]; /* indexed by slot id */
	u8 portSpeed_[maxDevices + 1] = {};
	/* Largest context-array size (LAST_CTX) written per slot: the
	 * output slot context is an Address Device snapshot, so a second
	 * endpoint of the slot must not shrink the array the first one
	 * grew (it would orphan the running context). */
	u8 slotCtxHi_[maxDevices + 1] = {};
	bool ctrlDone_ = false;
	u32 ctrlCc_ = 0;

	/* The interrupt IN endpoints, in configuration order. */
	struct intEp {
		struct trbRing ring;
		u8 slot = 0;
		u8 dci = 0;
		bool armed = false;
		bool done = false;
		u32 cc = 0;
	};
	struct intEp intEps_[maxIntEps];
	u32 intCount_ = 0;

	/* Bulk endpoints. A transfer is one TD of up to tdMax TRBs; the
	 * event names the TRB it completes, so the TD's TRB addresses and
	 * lengths are kept to compute the bytes moved and to ignore stray
	 * events of an earlier TD. */
	static constexpr u32 tdMax = 4;
	struct bulkEp {
		struct trbRing ring;
		u8 slot = 0;
		u8 dci = 0;
		u8 addr = 0;
		u32 nTrb = 0;
		u64 trbPa[tdMax] = {};
		u32 trbLen[tdMax] = {};
		bool done = false;
		u32 cc = 0;
		u32 actual = 0;
	};
	struct bulkEp bulkEps_[maxBulkEps];
	u32 bulkCount_ = 0;
	/* Records a transfer event for a bulk endpoint; false if none
	 * matches. */
	bool bulkEvent(u8 slot, u32 dci, u64 trbPa, u32 cc, u32 residue);
};
