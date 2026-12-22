// SPDX-License-Identifier: GPL-2.0
#include "sio.h"

#include "adt.h"
#include "mmio.h"
#include "printf.h"
#include "sysreg.h"

constexpr u32 sioCpuControl = 0x44;
constexpr u32 sioCpuStartBit = bit(4);
constexpr u32 sioMboxOffset = 0x8000;

constexpr u32 sioA2iControl = 0x110;
constexpr u32 sioA2iFull = bit(16);
constexpr u32 sioA2iSend0 = 0x800;
constexpr u32 sioA2iSend1 = 0x808;

constexpr u32 sioI2aControl = 0x114;
constexpr u32 sioI2aEmpty = bit(17);
/* 0x810/0x818 is the A2I loopback; the device FIFO lives at 0x830/0x838. */
constexpr u32 sioI2aRecv0 = 0x830;
constexpr u32 sioI2aRecv1 = 0x838;

static bool sioExpired(u64 startMs, u32 timeoutMs)
{
	return timerMs() - startMs >= timeoutMs;
}

bool sioInit(struct sioDev *s, const struct adt *adt)
{
	return sioInitNode(s, adt, "sio");
}

bool sioInitNode(struct sioDev *s, const struct adt *adt, const char *name)
{
	const struct adtNodeHdr *node = adtFindByName(adt, name);

	if (!node)
		return false;

	u64 base = adtRegPa(adt, node, adtParent(adt, node), 0);
	if (!base)
		return false;

	s->cpuBase = base;
	s->mbox = base + sioMboxOffset;
	return true;
}

struct sioMsg sioMgmtMsg(u8 ep, u8 type, u64 payload)
{
	struct sioMsg m = {
		.msg0 = payload | (u64)type << 52,
		.msg1 = ep,
	};

	return m;
}

struct sioMsg sioMakeMsg(u8 ep, u8 sub, u8 tag, u8 type, u8 param, u64 data)
{
	struct sioMsg m = {
		.msg0 = data << 32 | (u64)param << 24 | (u64)type << 16 |
			(u64)tag << 8 | sub,
		.msg1 = ep,
	};

	return m;
}

bool sioCpuRunning(const struct sioDev *s)
{
	return (read32(s->cpuBase + sioCpuControl) & sioCpuStartBit) != 0;
}

bool sioCpuStart(struct sioDev *s)
{
	write32(s->cpuBase + sioCpuControl,
		read32(s->cpuBase + sioCpuControl) | sioCpuStartBit);
	return sioCpuRunning(s);
}

void sioCpuStop(struct sioDev *s)
{
	write32(s->cpuBase + sioCpuControl,
		read32(s->cpuBase + sioCpuControl) & ~sioCpuStartBit);
}

void sioDumpState(const struct sioDev *s)
{
	u32 a2i = read32(s->mbox + sioA2iControl);
	u32 i2a = read32(s->mbox + sioI2aControl);

	printf("sio: cpu 0x44 = 0x%08x  a2i 0x110 = 0x%08x (full %u empty %u)"
	       "  i2a 0x114 = 0x%08x (full %u empty %u)\n",
	       read32(s->cpuBase + sioCpuControl), a2i, (a2i >> 16) & 1,
	       (a2i >> 17) & 1, i2a, (i2a >> 16) & 1, (i2a >> 17) & 1);
}

bool sioSend(struct sioDev *s, struct sioMsg msg)
{
	u64 start = timerMs();

	while (read32(s->mbox + sioA2iControl) & sioA2iFull) {
		if (sioExpired(start, 200))
			return false; /* mailbox stuck */
	}

	dmaWmb();
	write64(s->mbox + sioA2iSend0, msg.msg0);
	write64(s->mbox + sioA2iSend1, msg.msg1);
	return true;
}

bool sioRecv(struct sioDev *s, struct sioMsg *msg, u32 timeoutMs)
{
	u64 start = timerMs();

	for (;;) {
		if (!(read32(s->mbox + sioI2aControl) & sioI2aEmpty)) {
			msg->msg0 = read64(s->mbox + sioI2aRecv0);
			msg->msg1 = (u32)read64(s->mbox + sioI2aRecv1);
			dmaRmb();
			return true;
		}
		if (sioExpired(start, timeoutMs))
			return false;
	}
}