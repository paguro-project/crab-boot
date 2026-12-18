// SPDX-License-Identifier: GPL-2.0
#include "hid.h"

#include "dart.h"
#include "input.h"
#include "keymap.h"
#include "mmio.h"
#include "pmgr.h"
#include "printf.h"
#include "sio.h"
#include "spiHid.h"
#include "string.h"
#include "sysreg.h"

/*
 * Shared-memory ring for the SIO SPI channels (INPUT-DRIVERS.md §3.2).
 * The region handed to SIO (Setup PARAM 0x1) holds the ring descriptors
 * at fixed offsets; the packet buffers are separate statics so a DMA
 * write can never clobber a descriptor.
 */
constexpr u32 hidRingLen = 2048; /* descriptor region */
constexpr u32 hidRxLen = 2048;   /* RX packets: 8 x 256-byte slots */
constexpr u32 hidTxLen = 256;    /* TX packets */
/* The SIO takes ring addresses as page numbers (address >> 12). */
constexpr u32 hidRingAlign = 4096;

/*
 * Ring descriptor offsets observed on hardware: RX pointer/size at
 * 0x48/0x50, TX pointer/size at 0xa8/0xb0. Treat as observations.
 */
constexpr u32 ringRxPtr = 0x48;
constexpr u32 ringRxSize = 0x50;
constexpr u32 ringTxPtr = 0xa8;
constexpr u32 ringTxSize = 0xb0;
static_assert(ringRxSize + 8 <= hidRingLen);
static_assert(ringTxSize + 8 <= hidRingLen);

/* SPI HID application message types and DMA channels (observed on
 * hardware through the reference tracer). */
constexpr u32 sioTypeStart = 2;
constexpr u32 sioTypeSetup = 3;
constexpr u32 sioTypeSetupIo = 6;
constexpr u32 sioTypeAck = 0x65;
constexpr u32 sioTypeCompleteIo = 0x68;
constexpr u32 sioEpSpiTx = 0x1a;
constexpr u32 sioEpSpiRx = 0x1b;
constexpr u32 sioEpMbox = 0x20;

/*
 * RTKit management layer (mainline drivers/soc/apple/rtkit.c). The coprocessor speaks first: after the wakeup
 * message below it sends HELLO, then the endpoint map, then power-state
 * acks. The SPI HID endpoint only works once this completes.
 */
constexpr u8 rtEpMgmt = 0;
constexpr u8 rtTypeHello = 1;
constexpr u8 rtTypeHelloAck = 2;
constexpr u8 rtTypeStartEp = 5;
constexpr u8 rtTypeIopPwr = 6;
constexpr u8 rtTypeIopPwrAck = 7;
constexpr u8 rtTypeEpmap = 8;
constexpr u8 rtTypeApPwr = 0xb;
constexpr u64 rtEpmapDone = 1ull << 51;
constexpr u64 rtEpmapMore = 1ull;
constexpr u64 rtStartEpFlag = 1ull << 1;
constexpr u32 rtPowerInit = 0x220;
constexpr u32 rtPowerOn = 0x20;
constexpr u32 rtMinVer = 11;
constexpr u32 rtMaxVer = 12;

static struct sioDev gSio;
static struct pmgrDev gPmgr;
static bool gUp;
alignas(hidRingAlign) static u8 gRing[hidRingLen];
alignas(hidRingAlign) static u8 gRx[hidRxLen];
alignas(hidRingAlign) static u8 gTx[hidTxLen];
static SpiHidReasm gReasm;
/* Keys held per keyboard (USB = dev 0, internal = the rest), so one
 * keyboard's report never releases the other's keys. */
static u8 gPrevKeys[2][6];

/*
 * Internal keyboard message (linux drivers/input/keyboard/applespi.c,
 * struct message + struct keyboard_protocol; same layout observed on the
 * j313 over spi3): an 8-byte header (le16 type 0x0110, zero, counter,
 * le16 rsp_buf_len, le16 length 0x000a), then unknown1, modifiers,
 * unknown2, six HID key usages, fn_pressed and a le16 CRC-16 over
 * everything before it. The modifier bits follow the HID boot report
 * (applespi_controlcodes: bit 4 unused), so the message is rewritten as
 * a boot report and shares the USB decoder.
 */
constexpr u16 appleMsgKeyboard = 0x0110;
constexpr u16 appleKbdPayloadLen = 0x000a;
constexpr u32 appleMsgHeaderLen = 8;
constexpr u32 appleKbdMsgLen = appleMsgHeaderLen + appleKbdPayloadLen + 2;

static u16 le16At(const u8 *p)
{
	return (u16)(p[0] | (p[1] << 8));
}

static bool appleKbdToBoot(const u8 *data, u32 len, u8 boot[8])
{
	if (len < appleKbdMsgLen || le16At(data) != appleMsgKeyboard ||
	    le16At(data + 6) != appleKbdPayloadLen)
		return false;
	/* The SPI packet CRC already vouches for the bytes; the message CRC
	 * is only reported, once, if it disagrees with applespi.c. */
	static bool warned;
	if (!warned && spiHidCrc16(data, appleKbdMsgLen - 2) !=
			       le16At(data + appleKbdMsgLen - 2)) {
		printf("input: keyboard message crc differs from applespi\n");
		warned = true;
	}
	const u8 *k = data + appleMsgHeaderLen;
	boot[0] = k[1]; /* modifiers */
	boot[1] = 0;
	for (int i = 0; i < 6; i++)
		boot[2 + i] = k[3 + i];
	return true;
}

static bool hidReportToInput(u8 dev, const u8 *data, u32 len, void *ctx)
{
	(void)ctx;

	u8 boot[8];
	if (appleKbdToBoot(data, len, boot)) {
		data = boot;
		len = sizeof(boot);
	}

	/*
	 * Keyboard boot report: modifier, reserved byte, six key slots
	 * (HID 1.11 B.1). The slots are a set, not positions: a key moves
	 * between slots when another is released, so presses and releases
	 * come from set differences. Releases carry the key's code, so a
	 * consumer can tell which held key went up (auto-repeat).
	 */
	if (len == 8 && data[1] == 0) {
		u8 *prev = gPrevKeys[dev ? 1 : 0];
		const u8 *cur = data + 2;
		auto has = [](const u8 *set, u8 k) {
			for (int i = 0; i < 6; i++)
				if (set[i] == k)
					return true;
			return false;
		};
		for (int i = 0; i < 6; i++) {
			if (prev[i] && !has(cur, prev[i])) {
				struct inputEvent e = {
					.type = InputType::key,
					.code = keymapChar(prev[i], data[0]),
					.state = 0,
					.info = prev[i],
				};
				InputQueue::push(e);
			}
		}
		for (int i = 0; i < 6; i++) {
			/* 0x01-0x03 are rollover/error codes, not keys. */
			if (cur[i] > 3 && !has(prev, cur[i])) {
				struct inputEvent e = {
					.type = InputType::key,
					.code = keymapChar(cur[i], data[0]),
					.state = 1,
					.info = cur[i],
				};
				InputQueue::push(e);
			}
		}
		memcpy(prev, cur, 6);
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

static void hidPrintMsg(const struct sioMsg &m)
{
	u8 ep = (u8)(m.msg1 & 0xff);

	if (ep == rtEpMgmt) {
		printf("input: sio mgmt ep 00 type %02llx msg0 %016llx\n",
		       (m.msg0 >> 52) & 0xff, m.msg0);
		return;
	}
	printf("input: sio msg ep %02x sub %02x tag %02x type %02x param %02x"
	       " data %08llx\n",
	       ep, (u32)(m.msg0 & 0xff), (u32)((m.msg0 >> 8) & 0x3f),
	       (u32)((m.msg0 >> 16) & 0xff), (u32)((m.msg0 >> 24) & 0xff),
	       m.msg0 >> 32);
}

/* Syslog and some ioreport messages must be acked by echoing them, or
 * the coprocessor stalls (observed on hardware). */
static void hidMaybeEchoAck(const struct sioMsg &m)
{
	u8 ep = (u8)(m.msg1 & 0xff);
	u8 type = (u8)((m.msg0 >> 52) & 0xff);

	if (ep == 2 || (ep == 4 && (type == 8 || type == 0xc)))
		sioSend(&gSio, m);
}

/* One RTKit management handshake step outcome. */
enum class RtBoot {
	ok,
	noHello,
	badVersion,
	noEpmap,
	noSpiEp,
	noPower,
	mboxStuck,
};

static RtBoot hidRtkBoot(u32 *sysEps, bool *spiEp)
{
	struct sioMsg m;
	u64 start = timerMs();
	bool haveHello = false;
	bool gotEpmap = false;

	/*
	 * Sent unconditionally: it wakes an IOP that iBoot left sleeping
	 * (mainline rtkit.c boot path). The firmware then sends HELLO on its
	 * own.
	 */
	if (!sioSend(&gSio, sioMgmtMsg(rtEpMgmt, rtTypeIopPwr, rtPowerInit)))
		return RtBoot::mboxStuck;

	while (!gotEpmap && timerMs() - start < 3000) {
		if (!sioRecv(&gSio, &m, 20))
			continue;
		hidPrintMsg(m);

		u8 ep = (u8)(m.msg1 & 0xff);
		u8 type = (u8)((m.msg0 >> 52) & 0xff);
		if (ep != rtEpMgmt) {
			hidMaybeEchoAck(m);
			continue;
		}

		if (!haveHello) {
			if (type != rtTypeHello)
				return RtBoot::noHello;
			u32 minVer = (u32)(m.msg0 & 0xffff);
			u32 maxVer = (u32)((m.msg0 >> 16) & 0xffff);
			if (minVer > rtMaxVer || maxVer < rtMinVer)
				return RtBoot::badVersion;
			u32 want = maxVer < rtMaxVer ? maxVer : rtMaxVer;
			printf("input: rtkit hello, booting version %u\n", want);
			haveHello = true;
			if (!sioSend(&gSio,
				     sioMgmtMsg(rtEpMgmt, rtTypeHelloAck,
						(u64)want << 16 | want)))
				return RtBoot::mboxStuck;
			continue;
		}

		if (type != rtTypeEpmap) {
			/* Power acks also arrive after the map. */
			if (type == rtTypeIopPwrAck || type == rtTypeApPwr)
				continue;
			return RtBoot::noEpmap;
		}

		u32 bitmap = (u32)m.msg0;
		u32 base = (u32)((m.msg0 >> 32) & 7);
		for (u32 i = 0; i < 32; i++) {
			if (!(bitmap & (1u << i)))
				continue;
			u32 epIdx = 32 * base + i;
			printf("input: epmap: endpoint 0x%02x\n", epIdx);
			if (epIdx == sioEpMbox)
				*spiEp = true;
			else if (epIdx < 16)
				*sysEps |= 1u << epIdx;
		}

		gotEpmap = (m.msg0 >> 51) & 1;
		u64 reply = (u64)base << 32 | (gotEpmap ? rtEpmapDone
							: rtEpmapMore);
		if (!sioSend(&gSio,
			     sioMgmtMsg(rtEpMgmt, rtTypeEpmap, reply)))
			return RtBoot::mboxStuck;
	}

	if (!gotEpmap)
		return haveHello ? RtBoot::noEpmap : RtBoot::noHello;
	return RtBoot::ok;
}

bool hidStart(const struct adt *adt, const char **why)
{
	const char *dummy;
	if (!why)
		why = &dummy;

	DartResult dr = dartBypassByName(adt, "dart-sio");
	if (dr != DartResult::ok) {
		*why = dartResultName(dr);
		return false;
	}
	if (!sioInit(&gSio, adt)) {
		*why = "sio node or reg missing";
		return false;
	}

	/*
	 * iBoot leaves the SIO stopped with its power domains gated; the
	 * firmware only runs once the whole chain is ACTIVE and out of
	 * reset (t8103-pmgr.dtsi: ps_sio_busif -> ps_sio -> ps_sio_cpu).
	 */
	if (pmgrInit(&gPmgr, adt)) {
		static constexpr u32 sioDomains[] = { 0x1c0, 0x1c8, 0x1d0 };
		static constexpr const char *names[] = {
			"sio_busif", "sio", "sio_cpu",
		};
		for (u32 i = 0; i < arraySize(sioDomains); i++) {
			u32 reg = pmgrRead(&gPmgr, sioDomains[i]);
			printf("input: pmgr %s 0x%x = 0x%08x\n", names[i],
			       sioDomains[i], reg);
			if (pmgrDomainActive(&gPmgr, sioDomains[i]))
				continue;
			if (!pmgrPowerOn(&gPmgr, sioDomains[i])) {
				printf("input: pmgr %s did not reach ACTIVE\n",
				       names[i]);
				continue;
			}
			pmgrResetDeassert(&gPmgr, sioDomains[i]);
			printf("input: pmgr %s powered on\n", names[i]);
		}
	} else {
		printf("input: no pmgr node; sio power domains untouched\n");
	}

	if (!sioCpuRunning(&gSio)) {
		printf("input: sio cpu stopped; setting the start bit\n");
		sioCpuStart(&gSio);
		u64 start = timerMs();
		while (!sioCpuRunning(&gSio) && timerMs() - start < 100)
			;
		if (!sioCpuRunning(&gSio)) {
			sioDumpState(&gSio);
			*why = "sio cpu would not start (reg 0x44)";
			return false;
		}
	}

	/* Ring descriptors: with the MMU off, PA == VA for the statics. */
	write64((u64)(uintptrT)gRing + ringRxPtr, (u64)(uintptrT)gRx);
	write64((u64)(uintptrT)gRing + ringRxSize, hidRxLen);
	write64((u64)(uintptrT)gRing + ringTxPtr, (u64)(uintptrT)gTx);
	write64((u64)(uintptrT)gRing + ringTxSize, hidTxLen);

	u32 sysEps = 0;
	bool spiEp = false;
	RtBoot boot = hidRtkBoot(&sysEps, &spiEp);
	if (boot != RtBoot::ok) {
		sioDumpState(&gSio);
		static const char *names[] = {
			"no HELLO from the sio coprocessor",
			"rtkit version outside [11,12]",
			"no EPMAP after HELLO",
			"epmap has no 0x20 endpoint",
			"IOP never reached power ON",
			"sio mailbox stuck (A2I full)",
		};
		u32 idx = boot == RtBoot::noHello ? 0
			  : boot == RtBoot::badVersion ? 1
			  : boot == RtBoot::noEpmap ? 2
			  : boot == RtBoot::noSpiEp ? 3
			  : boot == RtBoot::noPower ? 4 : 5;
		*why = names[idx];
		return false;
	}

	/* Start the system endpoints RTKit requires to finish booting. */
	for (u32 i = 0; i < 16; i++) {
		if (!((sysEps >> i) & 1))
			continue;
		if (i != 1 && i != 2 && i != 3 && i != 4 && i != 8)
			continue;
		printf("input: rtkit: starting system endpoint 0x%02x\n", i);
		sioSend(&gSio,
			sioMgmtMsg(rtEpMgmt, rtTypeStartEp,
				   rtStartEpFlag | (u64)i << 32));
	}

	/* The firmware walks the IOP to ON and acks each step. */
	bool iopOn = false;
	u64 start = timerMs();
	struct sioMsg m;
	while (!iopOn && timerMs() - start < 2000) {
		if (!sioRecv(&gSio, &m, 20))
			continue;
		hidPrintMsg(m);
		if ((u8)(m.msg1 & 0xff) != rtEpMgmt) {
			hidMaybeEchoAck(m);
			continue;
		}
		u8 type = (u8)((m.msg0 >> 52) & 0xff);
		if (type == rtTypeIopPwrAck && (u32)(m.msg0 & 0xffff) ==
						       rtPowerOn)
			iopOn = true;
	}
	if (!iopOn) {
		sioDumpState(&gSio);
		*why = "IOP never reached power ON";
		return false;
	}

	/* Tells the IOP the AP is awake; enables syslog on its side. */
	if (!sioSend(&gSio, sioMgmtMsg(rtEpMgmt, rtTypeApPwr, rtPowerOn))) {
		sioDumpState(&gSio);
		*why = "sio mailbox stuck (A2I full)";
		return false;
	}

	if (!spiEp) {
		sioDumpState(&gSio);
		*why = "epmap has no 0x20 endpoint";
		return false;
	}

	u8 tag = 0;
	/* Second block ("maybe config", PARAM 0xb/0xc): its descriptor
	 * offsets are unknown; the TX ring is reused as a guess. */
	const struct sioMsg setup[] = {
		sioMakeMsg(sioEpMbox, 0, tag++, sioTypeStart, 0, 0),
		sioMakeMsg(sioEpMbox, 0, tag++, sioTypeSetup, 0x1,
			   (u64)(uintptrT)gRing >> 12),
		sioMakeMsg(sioEpMbox, 0, tag++, sioTypeSetup, 0x2,
			   hidRingLen / 8),
		sioMakeMsg(sioEpMbox, 0, tag++, sioTypeSetup, 0xb,
			   (u64)(uintptrT)gTx >> 12),
		sioMakeMsg(sioEpMbox, 0, tag++, sioTypeSetup, 0xc,
			   hidTxLen / 8),
	};
	for (const struct sioMsg &msg : setup) {
		if (!sioSend(&gSio, msg)) {
			sioDumpState(&gSio);
			*why = "sio mailbox stuck (A2I full)";
			return false;
		}
	}

	/*
	 * The device may ack every message or only the setup as a whole;
	 * drain the mailbox until the first Ack (0x65) shows up.
	 */
	bool acked = false;
	u32 others = 0;
	start = timerMs();
	while (!acked && timerMs() - start < 500) {
		if (!sioRecv(&gSio, &m, 10))
			continue;
		if ((u8)(m.msg1 & 0xff) == sioEpMbox &&
		    ((m.msg0 >> 16) & 0xff) == sioTypeAck) {
			acked = true;
			break;
		}
		hidPrintMsg(m);
		hidMaybeEchoAck(m);
		others++;
	}
	if (!acked) {
		sioDumpState(&gSio);
		*why = others ? "no ack, only unexpected messages"
			      : "no ack from the sio coprocessor";
		return false;
	}

	if (!sioSend(&gSio,
		     sioMakeMsg(sioEpMbox, sioEpSpiTx, tag++, sioTypeSetupIo,
				0, 0)) ||
	    !sioSend(&gSio,
		     sioMakeMsg(sioEpMbox, sioEpSpiRx, tag++, sioTypeSetupIo,
				0, 0))) {
		sioDumpState(&gSio);
		*why = "sio mailbox stuck (A2I full)";
		return false;
	}

	/* Watch briefly for the replies to the two SetupIO arms. */
	start = timerMs();
	u32 replies = 0;
	while (timerMs() - start < 100 && replies < 4) {
		if (sioRecv(&gSio, &m, 10)) {
			hidPrintMsg(m);
			replies++;
		}
	}

	gUp = true;
	*why = "ok";
	return true;
}

bool hidUp()
{
	return gUp;
}

static u32 hidDrainRx(hidReportCb cb, void *ctx)
{
	u32 packets = 0;

	/* Drain the RX buffer: 256-byte packets, CRC-checked. */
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
	return packets;
}

u32 hidPump(u32 timeoutMs, hidReportCb cb, void *ctx, u32 maxPackets)
{
	u64 start = timerMs();
	u32 packets = 0;

	for (;;) {
		struct sioMsg m;
		if (sioRecv(&gSio, &m, timeoutMs == 0 ? 0 : 20) &&
		    ((m.msg0 >> 16) & 0xff) == sioTypeCompleteIo)
			packets += hidDrainRx(cb, ctx);
		if (timeoutMs == 0 || packets >= maxPackets ||
		    timerMs() - start >= timeoutMs)
			break;
	}
	return packets;
}

static void hidDumpBuf(const char *label, const u8 *buf, u32 len)
{
	printf("input: %s:", label);
	for (u32 i = 0; i < len; i++)
		printf(" %02x", buf[i]);
	printf("\n");
}

void hidDumpRings()
{
	printf("input: ring rx ptr 0x%llx size %llu, tx ptr 0x%llx size %llu\n",
	       read64((u64)(uintptrT)gRing + ringRxPtr),
	       read64((u64)(uintptrT)gRing + ringRxSize),
	       read64((u64)(uintptrT)gRing + ringTxPtr),
	       read64((u64)(uintptrT)gRing + ringTxSize));
	hidDumpBuf("ring head", gRing, 32);
	hidDumpBuf("rx head", gRx, 32);
	hidDumpBuf("tx head", gTx, 16);
}

/* Exposed for the verbose session: boot reports go to the input ring. */
bool hidReportDefault(u8 dev, const u8 *data, u32 len, void *ctx)
{
	return hidReportToInput(dev, data, len, ctx);
}