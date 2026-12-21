// SPDX-License-Identifier: GPL-2.0
#include "trackpad.h"

#include "input.h"
#include "printf.h"
#include "spiHid.h"
#include "string.h"
#include "sysreg.h"

/*
 * Message layout: linux drivers/input/keyboard/applespi.c, struct message
 * (8-byte header: le16 type, zero, counter, le16 rsp_buf_len, le16 length;
 * then the payload and a le16 CRC-16 over everything before it; length
 * counts the payload without the CRC).
 */
constexpr u32 msgHeaderLen = 8;
constexpr u16 msgTouchpad = 0x0210;
constexpr u16 msgTpInfo = 0x1020;
constexpr u16 msgMtInit = 0x0252;
constexpr u16 mtInitCmd = 0x0102;

/* Packet header values (applespi.c PACKET_TYPE_WRITE, PACKET_DEV_INFO). */
constexpr u8 pktWrite = 0x40;
constexpr u8 devInfo = 0xd0;

/*
 * struct touchpad_protocol: unknown1[1], clicked, unknown2[28],
 * number_of_fingers, clicked2, unknown3[16], then struct tp_finger[]
 * (15 le16 each: origin, abs_x, abs_y, rel_x, rel_y, tool_major,
 * tool_minor, orientation, touch_major, touch_minor, unused[2], pressure,
 * multi, crc16). abs_y grows toward the top of the pad (applespi.c flips
 * it for the input layer).
 */
constexpr u32 tpClicked = 1;
constexpr u32 tpFingerCount = 30;
constexpr u32 tpHeaderLen = 48;
constexpr u32 tpFingerLen = 30;
constexpr u32 tpFingerAbsX = 2;
constexpr u32 tpFingerAbsY = 4;
constexpr u32 tpFingerTouchMajor = 16;
constexpr u32 tpMaxFingers = 11;

/* struct touchpad_info_protocol: unknown1[105], model_flags, model_no. */
constexpr u32 tpInfoModelFlags = 105;
constexpr u32 tpInfoModelNo = 106;

/* Reply windows for the init commands; applespi.c gives a command 1 s
 * before declaring it timed out. */
constexpr u32 initReplyMs = 1000;

static u16 le16At(const u8 *p)
{
	return (u16)(p[0] | (p[1] << 8));
}

static s16 s16At(const u8 *p)
{
	return (s16)le16At(p);
}

static void putLe16(u8 *p, u16 v)
{
	p[0] = (u8)v;
	p[1] = (u8)(v >> 8);
}

static s16 clampS16(s32 v)
{
	return v > 32767 ? 32767 : v < -32768 ? -32768 : (s16)v;
}

struct tpState {
	u8 counter;      /* applespi.c cmd_msg_cntr, one for all commands */
	bool infoSeen;
	bool modeSwitched;
	u8 contacts;     /* contacts in the previous frame */
	u8 clicked;
	s32 lastX, lastY;
	u32 frames;
	bool frameShown;
	bool unknownShown;
	bool crcWarned;
};
static tpState gTp;

/*
 * Builds and sends one command (applespi_send_cmd_msg): `payload` is the
 * message body without its CRC. rspBufLen 0 means "same as length".
 */
static bool tpSendCmd(u8 dev, u16 type, u8 zero, u16 rspBufLen,
		      const u8 *payload, u32 payloadLen)
{
	struct spiHidPkt pkt;
	memset(&pkt, 0, sizeof(pkt));

	u8 *m = pkt.data;
	u32 msgLen = msgHeaderLen + payloadLen + 2;
	putLe16(m, type);
	m[2] = zero;
	m[3] = gTp.counter++;
	putLe16(m + 4, rspBufLen ? rspBufLen : (u16)payloadLen);
	putLe16(m + 6, (u16)payloadLen);
	if (payloadLen)
		memcpy(m + msgHeaderLen, payload, payloadLen);
	putLe16(m + msgLen - 2, spiHidCrc16(m, msgLen - 2));

	pkt.flags = pktWrite;
	pkt.dev = dev;
	pkt.length = (u16)msgLen;
	pkt.crc16 = spiHidCrc16((const u8 *)&pkt, spihidPktLen - 2);

	u8 status[spihidStatusLen + 2];
	bool ok = spiHidWrite(pkt, status);
	printf("trackpad: cmd %04x dev %02x: status", type, dev);
	for (u32 i = 0; i < sizeof(status); i++)
		printf(" %02x", status[i]);
	printf(" (%s)\n", ok ? "ok" : "not accepted");
	return ok;
}

/* Init-time callback: trackpad first, then the keyboard decoder. */
static bool tpInitReport(u8 dev, const u8 *data, u32 len, void *ctx)
{
	(void)ctx;
	if (trackpadReport(dev, data, len))
		return true;
	printf("trackpad: other message dev %02x type %04x len %u\n", dev,
	       len >= 2 ? le16At(data) : 0, len);
	return true;
}

static void tpWaitFor(const bool &flag)
{
	u64 end = timerMs() + initReplyMs;
	while (!flag && timerMs() < end)
		spiHidPoll(20, tpInitReport, nullptr, 4);
}

bool trackpadInit()
{
	if (!spiHidUp())
		return false;

	/* Let a report already queued in the device go first. */
	spiHidPoll(20, tpInitReport, nullptr, 8);

	/* applespi_init: touchpad info first (it sizes the axes there),
	 * then the switch into multitouch reporting. */
	if (tpSendCmd(devInfo, msgTpInfo, 0x02, 0x0200, nullptr, 0))
		tpWaitFor(gTp.infoSeen);
	if (!gTp.infoSeen)
		printf("trackpad: no info reply\n");

	u8 cmd[2];
	putLe16(cmd, mtInitCmd);
	if (tpSendCmd(trackpadDev, msgMtInit, 0, 0, cmd, sizeof(cmd)))
		tpWaitFor(gTp.modeSwitched);
	printf("trackpad: multitouch mode %s\n",
	       gTp.modeSwitched ? "on" : "not acknowledged");
	return gTp.modeSwitched;
}

u32 trackpadFrames()
{
	return gTp.frames;
}

static bool tpMsgCrcOk(const u8 *data, u32 msgLen)
{
	return spiHidCrc16(data, msgLen - 2) == le16At(data + msgLen - 2);
}

static void tpPush(InputType type, u8 code, u8 state, s16 dx, s16 dy)
{
	struct inputEvent e = {
		.type = type,
		.code = code,
		.state = state,
		.info = trackpadDev,
		.dx = dx,
		.dy = dy,
	};
	InputQueue::push(e);
}

static void tpFrame(const u8 *tp, u32 n)
{
	/* Contacts are the fingers with a touch area (report_tp_state). */
	s32 sumX = 0, sumY = 0;
	u32 contacts = 0;
	for (u32 i = 0; i < n; i++) {
		const u8 *f = tp + tpHeaderLen + i * tpFingerLen;
		if (!s16At(f + tpFingerTouchMajor))
			continue;
		sumX += s16At(f + tpFingerAbsX);
		sumY += s16At(f + tpFingerAbsY);
		contacts++;
	}

	gTp.frames++;
	u8 clicked = tp[tpClicked] ? 1 : 0;
	if (!gTp.frameShown && (contacts || clicked)) {
		gTp.frameShown = true;
		printf("\ntrackpad: first touch: %u contact(s) at %d,%d, "
		       "click %u\n",
		       contacts, contacts ? sumX / (s32)contacts : 0,
		       contacts ? sumY / (s32)contacts : 0, clicked);
	}

	if (clicked != gTp.clicked) {
		gTp.clicked = clicked;
		tpPush(InputType::button, 1, clicked, 0, 0);
	}

	/* Centroid movement; a change in the number of contacts restarts
	 * it, so adding or lifting a finger never reads as a jump. */
	if (contacts != gTp.contacts) {
		gTp.contacts = (u8)contacts;
		tpPush(InputType::finger, (u8)contacts, contacts ? 1 : 0, 0,
		       0);
	} else if (contacts) {
		s32 x = sumX / (s32)contacts;
		s32 y = sumY / (s32)contacts;
		s32 dx = x - gTp.lastX;
		s32 dy = gTp.lastY - y; /* abs_y grows upward */
		if (dx || dy)
			tpPush(InputType::motion, (u8)contacts, 0,
			       clampS16(dx), clampS16(dy));
	}
	if (contacts) {
		gTp.lastX = sumX / (s32)contacts;
		gTp.lastY = sumY / (s32)contacts;
	}
}

bool trackpadReport(u8 dev, const u8 *data, u32 len)
{
	if (len < msgHeaderLen + 2)
		return false;
	u16 type = le16At(data);
	u32 msgLen = msgHeaderLen + le16At(data + 6) + 2;

	if (dev == devInfo && type == msgTpInfo) {
		if (len >= msgLen && msgLen > msgHeaderLen + tpInfoModelNo) {
			const u8 *p = data + msgHeaderLen;
			printf("trackpad: info: model 0x%02x flags 0x%02x%s\n",
			       p[tpInfoModelNo], p[tpInfoModelFlags],
			       tpMsgCrcOk(data, msgLen) ? "" : " (bad crc)");
		} else {
			printf("trackpad: short info reply (%u bytes)\n", len);
		}
		gTp.infoSeen = true;
		return true;
	}

	if (dev != trackpadDev)
		return false;

	if (type == msgMtInit) {
		/* The reply has length 0 and rsp_buf_len 2 ("modeswitch done"
		 * in applespi_handle_cmd_response). */
		printf("trackpad: mode switch reply: length %u rsp_buf_len %u\n",
		       le16At(data + 6), le16At(data + 4));
		gTp.modeSwitched = true;
		return true;
	}

	if (type == msgTouchpad && len >= msgHeaderLen + tpHeaderLen &&
	    len >= msgLen) {
		const u8 *tp = data + msgHeaderLen;
		u32 n = tp[tpFingerCount];
		/* applespi_got_data: length + 2 == struct_size(fingers). */
		if (msgLen - msgHeaderLen == tpHeaderLen + n * tpFingerLen) {
			if (!gTp.crcWarned && !tpMsgCrcOk(data, msgLen)) {
				gTp.crcWarned = true;
				printf("\ntrackpad: message crc differs from "
				       "applespi\n");
			}
			tpFrame(tp, n > tpMaxFingers ? tpMaxFingers : n);
			return true;
		}
	}

	/* Anything else from the trackpad: show its head once, so a
	 * different firmware format can be read off the screen. */
	if (!gTp.unknownShown) {
		gTp.unknownShown = true;
		printf("\ntrackpad: unknown message type %04x len %u:", type,
		       len);
		for (u32 i = 0; i < len && i < 48; i++)
			printf("%s%02x", i && !(i % 16) ? "\n   " : " ",
			       data[i]);
		printf("\n");
	}
	return true;
}
