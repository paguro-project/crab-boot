// SPDX-License-Identifier: GPL-2.0
/*
 * SMC key writes (smc.h). Message layout, mainline drivers/mfd/macsmc.c:
 * command in bits 7:0, message id 15:12, size 23:16, write size 31:24,
 * argument (the key) 63:32. A command's reply carries the same id and a
 * result byte in 7:0 (0 = done). SMC_MSG_INITIALIZE (0x17) is answered
 * with the address of the shared buffer, in the SRAM the second reg of
 * the "smc" node covers.
 */
#include "smc.h"

#include "mmio.h"
#include "printf.h"
#include "rtkit.h"
#include "sysreg.h"

namespace {

constexpr u8 smcEndpoint = 0x20;
constexpr u8 msgWriteKey = 0x11;
constexpr u8 msgInitialize = 0x17;
constexpr u8 msgNotification = 0x18;
constexpr u32 cmdTimeoutMs = 500; /* SMC_TIMEOUT_MS */
constexpr u32 shmemSize = 0x1000; /* SMC_SHMEM_SIZE */

struct rtkit gRtk;
u64 gShmem;
u32 gMsgId;
bool gReady;

/* The next reply on the SMC endpoint, notifications skipped. */
bool smcReply(u64 *reply)
{
	u64 start = timerMs();
	while (timerMs() - start < cmdTimeoutMs) {
		u8 ep;
		u64 m;
		s32 got = rtkitRecv(gRtk, &ep, &m, 20);
		if (got < 0)
			return false;
		if (!got)
			continue;
		if (ep != smcEndpoint) {
			printf("smc: message to endpoint 0x%02x: 0x%016llx\n", ep,
			       m);
			continue;
		}
		if ((u8)m == msgNotification && gShmem) {
			printf("smc: notification 0x%08llx\n", m >> 32);
			continue;
		}
		*reply = m;
		return true;
	}
	return false;
}

struct keyText {
	char s[5];
};

keyText keyName(u32 key)
{
	keyText t;
	for (u32 i = 0; i < 4; i++)
		t.s[i] = (char)(key >> (24 - 8 * i));
	t.s[4] = 0;
	return t;
}

} // namespace

bool smcOpen(const struct adt *adt, const char **why)
{
	const char *dummy;
	if (!why)
		why = &dummy;
	if (gReady)
		return true;

	/* The message buffer is in the SMC's SRAM: no RAM to give it. */
	if (!rtkitInit(gRtk, adt, "smc", "smc", true)) {
		*why = "no SMC in the device tree";
		return false;
	}
	const struct adtNodeHdr *node = adtFindByName(adt, "smc");
	u64 sram = adtRegPa(adt, node, adtParent(adt, node), 1);
	printf("smc: asc 0x%llx, sram 0x%llx\n", gRtk.mbox.cpuBase, sram);

	if (!rtkitBoot(gRtk, why))
		return false;
	if (!rtkitStartEp(gRtk, smcEndpoint)) {
		*why = "SMC mailbox stuck";
		return false;
	}
	gMsgId = 0;
	gShmem = 0;
	if (!rtkitSend(gRtk, smcEndpoint,
		       msgInitialize | (u64)(gMsgId++ & 0xf) << 12)) {
		*why = "SMC mailbox stuck";
		return false;
	}
	u64 reply;
	if (!smcReply(&reply) || !reply || (reply & 3)) {
		*why = "SMC gave no message buffer";
		return false;
	}
	/* macsmc.c (apple_smc_rtkit_shmem_setup) expects the buffer in the
	 * 1 MiB SRAM window of t8103.dtsi; the ADT's second reg is only
	 * assumed to be that window, so a mismatch is reported, not fatal. */
	if (sram && (reply < sram || reply - sram >= 0x100000))
		printf("smc: buffer 0x%llx is not in reg[1] 0x%llx\n", reply,
		       sram);
	gShmem = reply;
	gReady = true;
	printf("smc: ready, buffer at 0x%llx\n", gShmem);
	return true;
}

bool smcReady(void)
{
	return gReady;
}

bool smcWriteU32(u32 key, u32 value)
{
	if (!gReady)
		return false;
	/* Byte stores: the buffer is Device memory and may not be
	 * 4-aligned for every key. */
	for (u32 i = 0; i < 4; i++)
		*(volatile u8 *)(uintptrT)(gShmem + i) = (u8)(value >> (8 * i));
	static_assert(4 <= shmemSize);
	dmaWmb();

	u32 id = gMsgId++ & 0xf;
	/* Write: size = the length, write size 0 (macsmc.c: "that's how
	 * the SMC protocol works"). */
	u64 msg = msgWriteKey | (u64)id << 12 | (u64)4 << 16 | (u64)key << 32;
	if (!rtkitSend(gRtk, smcEndpoint, msg))
		return false;
	u64 reply;
	if (!smcReply(&reply)) {
		printf("smc: no reply writing %s\n", keyName(key).s);
		return false;
	}
	if (((reply >> 12) & 0xf) != id || (u8)reply) {
		printf("smc: writing %s: reply 0x%016llx\n", keyName(key).s,
		       reply);
		return false;
	}
	return true;
}

void smcClose(void)
{
	if (!gReady)
		return;
	rtkitQuiesce(gRtk);
	gReady = false;
}
