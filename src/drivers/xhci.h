// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal xHCI host controller (roadmap R1, docs-untracked/USB-SUPPORT.md
 * U1-U2): capability read, HCE reset, event/command rings, port power and
 * reset, slot addressing and EP0 control transfers. Polled, no interrupts,
 * no heap: every DMA buffer is a static array (PA == VA with the MMU off).
 *
 * Register and TRB layouts follow the xHCI specification as implemented by
 * QEMU's xhci model and the Linux xhci driver (they agree field for field).
 */

#pragma once

#include "types.h"

/* PORTSC bits (xHCI spec 5.4.8). */
constexpr u32 portCcs = 1u << 0;  /* current connect status */
constexpr u32 portCsc = 1u << 17; /* connect status change */
constexpr u32 portPr = 1u << 4;  /* port reset */
constexpr u32 portPp = 1u << 9;  /* port power */
constexpr u32 portLws = 1 << 16; /* local write status */
constexpr u32 portSpeedShift = 10;
constexpr u32 portSpeedMask = 0xf << portSpeedShift;

/* Event TRB types (xHCI spec 6.4.6). */
constexpr u32 evTransfer = 32;
constexpr u32 evCommandComplete = 33;
constexpr u32 evPortStatusChange = 34;

/* Completion codes: CC_SUCCESS is 1, not 0. */
constexpr u32 ccSuccess = 1;

/* Transfer Request Block: DW0/DW1 parameter, DW2 status, DW3 control. */
struct trb {
	u64 param;
	u32 status;
	u32 control;
};

/* Input context for the Address Device command. Each block is one context
 * stride (32 bytes, as QEMU and Linux lay them out): control, slot context,
 * then the EP0 context at +64. */
struct inputContext {
	u32 ic[8];     /* [0] drop flags, [1] add flags: 3 = slot + EP0 */
	u32 slot[8];   /* [0] hub path, [1] 23:16 root port, [2] 31:22 interrupter,
			 [3] slot state */
	u32 ep[8];     /* [0] state/interval, [1] type+MPS+mult, [2] dequeue low
			 + cycle, [3] dequeue high, [4] reserved */
};

class Xhci {
public:
	/* Reads the capabilities, resets the controller and sets up the event
	 * ring, the device context base address array and the command ring.
	 * `regs` is the physical base of the xHCI register window. */
	bool init(u64 regs);

	u32 maxPorts() const { return maxPorts_; }
	u32 slotCount() const { return slotCount_; }

	u32 portStatus(u32 port) const;
	bool setPortPower(u32 port);
	/* Drives PORTSC.PR and waits for the reset to finish. */
	bool resetPort(u32 port);

	/* Enables a slot for `port` and addresses it. Returns the slot id,
	 * 0 on failure. */
	u8 addressDevice(u32 port);

	/* EP0 control transfer: `setup` is the 8-byte setup packet, the data
	 * stage moves `len` bytes to/from `buf`. */
	bool controlTransfer(u8 slot, const u8 setup[8], u8 *buf, u32 len,
			     bool in);

	/*
	 * Enables the interrupt IN endpoint `epIndex` of `slot` (Configure
	 * Endpoint command on the first call) and arms one transfer of `len`
	 * bytes into `buf`, `mps` being the endpoint's max packet size.
	 * Polls up to `spin` iterations for the report. Returns false on
	 * error or timeout; the next call re-arms the same endpoint.
	 */
	bool interruptIn(u8 slot, u8 epIndex, u16 mps, u8 *buf, u32 len,
			 u32 spin);

private:
	u32 rd32(u32 off) const;
	void wr32(u32 off, u32 val);

	/* Consumes events until one of `type` shows up; copies its status and
	 * control words. False on timeout after `spin` polls. */
	bool waitEvent(u32 type, u32 *status, u32 *control, u32 spin = 2000000);

	u64 regs_ = 0;
	u32 capLen_ = 0;
	u32 maxPorts_ = 0;
	u32 slotCount_ = 0;
	u64 doorbell_ = 0; /* doorbell array, absolute */
	u32 rtOff_ = 0;    /* runtime register space, offset from regs_ */
	u64 cmdRing_ = 0;  /* TRB array backing the command ring */
	u32 evIdx_ = 0;    /* event ring dequeue index */
	bool evCycle_ = true; /* event ring cycle bit, starts at 1 */
	u32 ep0Used_ = 0;  /* EP0 ring TRBs consumed by transfers */
	bool intEpReady_ = false; /* interrupt endpoint configured */
	bool intCycle_ = true;    /* cycle bit of the single-TRB int ring */
};