// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "adt.h"
#include "sio.h"
#include "types.h"

/*
 * RTKit, the firmware of Apple's coprocessors (SMC, ANS, ...), as a
 * client on its ASC mailbox (sio.h). Protocol: mainline
 * drivers/soc/apple/rtkit.c. Management messages go to endpoint 0 with
 * the type in bits 59:52; the system endpoints (crashlog 1, syslog 2,
 * debug 3, ioreport 4, oslog 8) are started during the handshake and
 * served by rtkitRecv; endpoints from 0x20 up belong to the application
 * (SMC keys, NVMe) and are handed to the caller.
 *
 * Shared buffers the firmware asks for come either from the
 * coprocessor's own SRAM (the SMC: it gives the address, nothing to
 * answer) or from us (the ANS: `alloc` provides RAM the coprocessor may
 * reach, and its address is sent back).
 */

/* Gives `size` bytes the coprocessor may DMA to; false when out. */
using rtkitAllocFn = bool (*)(void *ctx, u32 size, u64 *addr);

struct rtkitBuffer {
	u64 addr; /* as the coprocessor sees it (physical here) */
	u32 size;
};

struct rtkit {
	struct sioDev mbox;
	const char *name; /* log prefix */
	bool sram;
	rtkitAllocFn alloc;
	void *allocCtx;

	u32 iopPower, apPower; /* last acknowledged power states */
	bool crashed;
	struct rtkitBuffer crashlog, syslog, ioreport;
	u32 syslogEntries, syslogEntrySize;
};

/* Power states (rtkit.c enum apple_rtkit_pwr_state). */
constexpr u32 rtkitPowerOff = 0x00;
constexpr u32 rtkitPowerSleep = 0x01;
constexpr u32 rtkitPowerQuiesced = 0x10;
constexpr u32 rtkitPowerOn = 0x20;

/* Mailbox of the ADT node `node`; no message is sent yet. */
bool rtkitInit(struct rtkit &r, const struct adt *adt, const char *node,
	       const char *name, bool sram, rtkitAllocFn alloc = nullptr,
	       void *allocCtx = nullptr);

/*
 * Starts the coprocessor if it is stopped, wakes it (it may be running
 * or asleep from iBoot), answers HELLO and the endpoint map, starts the
 * system endpoints and waits for the IOP to reach ON, then tells it the
 * AP is on. False with `*why` set when a step fails.
 */
bool rtkitBoot(struct rtkit &r, const char **why);

bool rtkitStartEp(struct rtkit &r, u8 ep);
bool rtkitSend(struct rtkit &r, u8 ep, u64 msg);

/*
 * Waits up to timeoutMs for a message to an application endpoint,
 * serving management and system messages meanwhile. 1: `*ep`/`*msg`
 * hold it; 0: none came; -1: the coprocessor crashed or a system
 * message could not be served.
 */
s32 rtkitRecv(struct rtkit &r, u8 *ep, u64 *msg, u32 timeoutMs);

/* AP to QUIESCED, then the IOP to QUIESCED (the clean state before a
 * reset or a handover). */
bool rtkitQuiesce(struct rtkit &r);

/* AP to QUIESCED, the IOP to SLEEP, then the coprocessor CPU stopped:
 * the state the next owner can reset from (drivers/nvme/host/apple.c
 * soft-resets a stopped ANS). */
bool rtkitSleep(struct rtkit &r);
