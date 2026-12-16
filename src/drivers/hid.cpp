// SPDX-License-Identifier: GPL-2.0
#include "hid.h"

#include "dart.h"
#include "input.h"
#include "keymap.h"
#include "mmio.h"
#include "sio.h"
#include "spiHid.h"
#include "string.h"
#include "sysreg.h"

/* Shared-memory rings for the SIO SPI channels (INPUT-DRIVERS.md §3.2). */
constexpr u32 hidRxLen = 1024;
constexpr u32 hidTxLen = 64;

/*
 * Ring descriptor offsets observed by the tracer
 * (hardware observation:118-127): RX pointer/size at
 * 0x48/0x50, TX pointer/size at 0xa8/0xb0. Treat as observations.
 */
constexpr u32 ringRxPtr = 0x48;
constexpr u32 ringRxSize = 0x50;
constexpr u32 ringTxPtr = 0xa8;
constexpr u32 ringTxSize = 0xb0;

/* SIO message types and SPI endpoints (hardware observation). */
constexpr u32 sioTypeStart = 2;
constexpr u32 sioTypeSetup = 3;
constexpr u32 sioTypeSetupIo = 6;
constexpr u32 sioTypeAck = 0x65;
constexpr u32 sioTypeCompleteIo = 0x68;
constexpr u32 sioEpSpiTx = 0x1a;
constexpr u32 sioEpSpiRx = 0x1b;
constexpr u32 sioEpMbox = 0x20;

static struct sioDev gSio;
static u8 gRx[hidRxLen] __attribute__((aligned(16)));
static u8 gTx[hidTxLen] __attribute__((aligned(16)));
static SpiHidReasm gReasm;
static u8 gPrevKeys[6];

static u64 hidNowMs(void)
{
	static u64 freq;

	if (!freq)
		freq = readSysreg(Sysreg::cntfrqEl0);
	return readSysreg(Sysreg::cntpctEl0) / freq;
}

static bool hidReportToInput(u8 dev, const u8 *data, u32 len, void *ctx)
{
	(void)ctx;

	/* Keyboard boot report: modifier, reserved byte, six key slots. */
	if (len == 8 && data[1] == 0) {
		u8 cur[6];
		for (int i = 0; i < 6; i++)
			cur[i] = data[2 + i];
		for (int i = 0; i < 6; i++) {
			if (cur[i] == gPrevKeys[i])
				continue;
			struct inputEvent e = {
				.type = InputType::key,
				.code = cur[i] ? keymapChar(cur[i], data[0])
					       : keymapNone,
				.state = (u8)(cur[i] ? 1 : 0),
				.info = 0,
			};
			InputQueue::push(e);
		}
		memcpy(gPrevKeys, cur, sizeof(cur));
		return true;
	}

	/*
	 * Trackpad and unknown reports: one raw event carrying the device
	 * and length; the multitouch decode lands in phase P3 once the
	 * report format is seen on hardware (INPUT-DRIVERS.md §6.5).
	 */
	struct inputEvent e = {
		.type = InputType::finger,
		.code = dev,
		.state = 1,
		.info = (u16)len,
	};
	InputQueue::push(e);
	return true;
}

bool hidStart(const struct adt *adt)
{
	if (!dartBypassByName(adt, "dart-sio"))
		return false;
	if (!sioInit(&gSio, adt))
		return false;
	if (!sioCpuStart(&gSio))
		return false;

	/* Ring descriptors: with the MMU off, PA == VA for the statics. */
	write64((u64)(uintptrT)gRx + ringRxPtr, (u64)(uintptrT)gRx);
	write64((u64)(uintptrT)gRx + ringRxSize, hidRxLen);
	write64((u64)(uintptrT)gTx + ringTxPtr, (u64)(uintptrT)gTx);
	write64((u64)(uintptrT)gTx + ringTxSize, hidTxLen);

	u8 tag = 0;
	sioSend(&gSio, sioMakeMsg(sioEpMbox, tag++, sioTypeStart, 0, 0));
	sioSend(&gSio,
		 sioMakeMsg(sioEpMbox, tag++, sioTypeSetup, 0x1,
			 (u64)(uintptrT)gRx >> 12));
	sioSend(&gSio, sioMakeMsg(sioEpMbox, tag++, sioTypeSetup, 0x2,
				 hidRxLen / 8));
	/* Second block ("maybe config", PARAM 0xb/0xc): the tracer never
	 * showed its descriptor offsets; reuse the TX ring as a guess. */
	sioSend(&gSio, sioMakeMsg(sioEpMbox, tag++, sioTypeSetup, 0xb,
				 (u64)(uintptrT)gTx >> 12));
	sioSend(&gSio, sioMakeMsg(sioEpMbox, tag++, sioTypeSetup, 0xc,
				 hidTxLen / 8));

	struct sioMsg m;
	if (!sioRecv(&gSio, &m, 200))
		return false; /* no ack: the SIO coprocessor is not alive */
	if (((m.msg0 >> 16) & 0xff) != sioTypeAck)
		return false;

	sioSend(&gSio, sioMakeMsg(sioEpSpiTx, tag++, sioTypeSetupIo, 0, 0));
	sioSend(&gSio, sioMakeMsg(sioEpSpiRx, tag++, sioTypeSetupIo, 0, 0));
	return true;
}

u32 hidPump(u32 timeoutMs, hidReportCb cb, void *ctx, u32 maxPackets)
{
	u64 start = hidNowMs();
	u32 packets = 0;

	while (hidNowMs() - start < timeoutMs && packets < maxPackets) {
		struct sioMsg m;
		if (!sioRecv(&gSio, &m, 20))
			continue;
		if (((m.msg0 >> 16) & 0xff) != sioTypeCompleteIo)
			continue;

		/* Drain the RX ring: 256-byte packets, CRC-checked. */
		for (u32 off = 0; off + spihidPktLen <= hidRxLen;
		     off += spihidPktLen) {
			const struct spiHidPkt *p =
				(const struct spiHidPkt *)(gRx + off);
			if (!p->length || p->length > spihidDataMax)
				continue;
			if (spiHidCrc16((const u8 *)p, spihidPktLen - 2) !=
			    p->crc16)
				continue;
			packets++;
			gReasm.push(*p, cb, ctx);
		}
	}
	return packets;
}

/* Exposed for the verbose session: boot reports go to the input ring. */
bool hidReportDefault(u8 dev, const u8 *data, u32 len, void *ctx)
{
	return hidReportToInput(dev, data, len, ctx);
}