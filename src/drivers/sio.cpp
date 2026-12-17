// SPDX-License-Identifier: GPL-2.0
#include "sio.h"

#include "adt.h"
#include "mmio.h"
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
constexpr u32 sioI2aRecv0 = 0x810;
constexpr u32 sioI2aRecv1 = 0x818;

/* Millis since boot; CNTFRQ is fixed on T8103. */
static u64 sioNowMs(void)
{
	static u64 freq;

	if (!freq)
		freq = readSysreg(Sysreg::cntfrqEl0);
	return readSysreg(Sysreg::cntpctEl0) / freq;
}

static bool sioExpired(u64 startMs, u32 timeoutMs)
{
	return sioNowMs() - startMs >= timeoutMs;
}

bool sioInit(struct sioDev *s, const struct adt *adt)
{
	const struct adtNodeHdr *node = adtFindByName(adt, "sio");

	if (!node)
		return false;

	u64 base = adtRegPa(adt, node, adtParent(adt, node), 0);
	if (!base)
		return false;

	s->cpuBase = base;
	s->mbox = base + sioMboxOffset;
	return true;
}

struct sioMsg sioMakeMsg(u8 ep, u8 tag, u8 type, u8 param, u64 data)
{
	struct sioMsg m = {
		.msg0 = data << 32 | (u64)param << 24 | (u64)type << 16 |
			(u64)tag << 8 | ep,
		.msg1 = 0,
	};

	return m;
}

bool sioCpuStart(struct sioDev *s)
{
	write32(s->cpuBase + sioCpuControl, sioCpuStartBit);
	return (read32(s->cpuBase + sioCpuControl) & sioCpuStartBit) != 0;
}

bool sioSend(struct sioDev *s, struct sioMsg msg)
{
	u64 start = sioNowMs();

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
	u64 start = sioNowMs();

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