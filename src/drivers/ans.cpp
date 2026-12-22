// SPDX-License-Identifier: GPL-2.0
/*
 * Apple NVMe, read-only (ans.h). Order and registers: mainline
 * drivers/nvme/host/apple.c (apple_nvme_reset_work, the t8103 submit
 * path, apple_nvme_disable) with the standard NVMe 1.4 registers and
 * admin commands:
 *
 *   ANS2 (t8103, "has_lsq_nvmmu"): BOOT_STATUS 0x1300 = 0xde71ce55 once
 *   the firmware is up; linear submission queues enabled at 0x24908
 *   bit 0; MAX_PEND_CMDS 0x1210 = depth | depth << 16; NVMMU: NUM_TCBS
 *   0x28100 = depth - 1, TCB arrays for the admin and I/O queues at
 *   0x28108 / 0x28110; a submission is the command and its TCB in slot
 *   `tag`, then the slot number written to 0x2490c (admin) / 0x24910
 *   (I/O); after a completion the TCB is invalidated (0x28118, status
 *   0x28120); completion doorbells 0x1004 / 0x100c.
 *
 *   NVMe: CAP 0x0, CC 0x14 (EN bit 0, IOSQES 19:16, IOCQES 23:20, SHN
 *   15:14), CSTS 0x1c (RDY bit 0, CFS bit 1, SHST 3:2), AQA 0x24, ASQ
 *   0x28, ACQ 0x30. Admin: delete SQ 0x00, create SQ 0x01, delete CQ
 *   0x04, create CQ 0x05, identify 0x06; I/O: read 0x02.
 *
 * One command at a time, slot 0, 64-entry queues.
 */
#include "ans.h"

#include "adt.h"
#include "crumb.h"
#include "mmio.h"
#include "pmgr.h"
#include "printf.h"
#include "rtkit.h"
#include "sart.h"
#include "string.h"
#include "sysreg.h"

namespace {

constexpr u32 regCap = 0x0;
constexpr u32 regCc = 0x14;
constexpr u32 regCsts = 0x1c;
constexpr u32 regAqa = 0x24;
constexpr u32 regAsq = 0x28;
constexpr u32 regAcq = 0x30;
constexpr u32 regAcqDb = 0x1004;
constexpr u32 regIocqDb = 0x100c;
constexpr u32 regMaxPend = 0x1210;
constexpr u32 regBootStatus = 0x1300;
constexpr u32 regLinearSq = 0x24908;
constexpr u32 regLinearAsqDb = 0x2490c;
constexpr u32 regLinearIosqDb = 0x24910;
constexpr u32 regNumTcbs = 0x28100;
constexpr u32 regAsqTcb = 0x28108;
constexpr u32 regIosqTcb = 0x28110;
constexpr u32 regTcbInval = 0x28118;
constexpr u32 regTcbStat = 0x28120;

constexpr u32 bootStatusOk = 0xde71ce55;
constexpr u32 ccEn = bit(0);
constexpr u32 ccShnMask = 3u << 14;
constexpr u32 ccShnNormal = 1u << 14;
constexpr u32 ccQueueEntries = 4u << 20 | 6u << 16; /* 16 B CQE, 64 B SQE */
constexpr u32 cstsRdy = bit(0);
constexpr u32 cstsCfs = bit(1);
constexpr u32 cstsShstDone = 2u << 2;

constexpr u8 opDeleteSq = 0x00;
constexpr u8 opCreateSq = 0x01;
constexpr u8 opDeleteCq = 0x04;
constexpr u8 opCreateCq = 0x05;
constexpr u8 opIdentify = 0x06;
constexpr u8 opRead = 0x02;
constexpr u32 queueContiguous = bit(0);

constexpr u32 depth = 64;
constexpr u32 nsid = 1;
constexpr u32 tcbDmaFromDevice = bit(0);
constexpr u32 tcbDmaToDevice = bit(1);
constexpr u32 cmdTimeoutMs = 1000;

/* t8103-pmgr.dtsi: ps_ans2 @0x3f0, ps_apcie @0x348, ps_apcie_st @0x418
 * (parents ps_apcie and ps_ans2), the domains of the nvme node. */
constexpr u32 psAns2 = 0x3f0;
constexpr u32 psApcie = 0x348;
constexpr u32 psApcieSt = 0x418;

/* t8103.dtsi: nvme@27bcc0000, reg "nvme" and "ans". */
constexpr u64 t8103Nvme = 0x27bcc0000ull;
constexpr u64 t8103Asc = 0x277400000ull;

struct [[gnu::packed]] nvmeCmd {
	u8 opcode, flags, tag, rsvd;
	u32 nsid, cdw2, cdw3;
	u64 metadata, prp1, prp2;
	u32 cdw10, cdw11, cdw12, cdw13, cdw14, cdw15;
};
static_assert(sizeof(struct nvmeCmd) == 64);

struct [[gnu::packed]] nvmeCqe {
	u64 result;
	u32 rsvd;
	u16 tag;
	u16 status;
};
static_assert(sizeof(struct nvmeCqe) == 16);

/* struct apple_nvmmu_tcb (apple.c). */
struct [[gnu::packed]] nvmmuTcb {
	u8 opcode, dmaFlags, commandId, unk0;
	u16 length;
	u8 unk1[18];
	u64 prp1, prp2;
	u8 unk2[16];
	u8 aesIv[8];
	u8 aesUnk[64];
};
static_assert(sizeof(struct nvmmuTcb) == 128);

/* The 1 MiB DMA pool, 16 KiB aligned. */
constexpr u64 poolSize = 1u << 20;
constexpr u64 offAdmin = 0x0000; /* tcbs 8K, cmds 4K, cqes 1K */
constexpr u64 offIo = 0x4000;
constexpr u64 offData = 0x8000; /* 16 KiB bounce buffer */
constexpr u64 offRtkit = 0x10000; /* firmware buffers from here */

struct queue {
	struct nvmmuTcb *tcbs;
	struct nvmeCmd *cmds;
	struct nvmeCqe *cqes;
	u32 head;
	u8 phase;
	bool admin;
};

u64 gPool;
u64 gPoolNext;
u64 gBase; /* NVMe registers */
struct sartDev gSart;
struct rtkit gRtk;
struct queue gAdmin, gIo;
bool gOpen, gIoQueues;
u32 gBlockSize;
u64 gBlocks;

template <typename T> T *at(u64 off)
{
	return reinterpret_cast<T *>((uintptrT)(gPool + off));
}

void write64Split(u64 addr, u64 v)
{
	write32(addr, (u32)v);
	write32(addr + 4, (u32)(v >> 32));
}

bool poolAlloc(void *, u32 size, u64 *addr)
{
	u64 a = alignUp(gPoolNext, 0x4000ull);
	if (a + size > gPool + poolSize)
		return false;
	gPoolNext = a + size;
	*addr = a;
	return true;
}

void queueInit(struct queue &q, u64 off, bool admin)
{
	q.tcbs = at<struct nvmmuTcb>(off);
	q.cmds = at<struct nvmeCmd>(off + 0x2000);
	q.cqes = at<struct nvmeCqe>(off + 0x3000);
	q.head = 0;
	q.phase = 1;
	q.admin = admin;
}

/* Serves the ANS's syslog while waiting. */
void pollFirmware(void)
{
	u8 ep;
	u64 m;
	if (rtkitRecv(gRtk, &ep, &m, 0) > 0)
		printf("ans: ep 0x%02x message 0x%016llx\n", ep, m);
}

bool waitCsts(u32 mask, u32 want, u32 timeoutMs)
{
	u64 start = timerMs();
	while ((read32(gBase + regCsts) & mask) != want) {
		if (timerMs() - start >= timeoutMs)
			return false;
		pollFirmware();
	}
	return true;
}

bool exec(struct queue &q, const struct nvmeCmd &c, u64 *result = nullptr)
{
	const u8 tag = 0;
	struct nvmeCmd *cmd = &q.cmds[tag];
	struct nvmmuTcb *tcb = &q.tcbs[tag];
	memcpy(cmd, &c, sizeof(c));
	cmd->tag = tag;
	memset(tcb, 0, sizeof(*tcb));
	tcb->dmaFlags = !c.prp1 ? 0 : (c.opcode & 1) ? tcbDmaToDevice
						     : tcbDmaFromDevice;
	tcb->commandId = tag;
	tcb->length = (u16)c.cdw12;
	tcb->prp1 = c.prp1;
	tcb->prp2 = c.prp2;
	dmaWmb(); /* the command and its TCB before the doorbell */

	write32(gBase + (q.admin ? regLinearAsqDb : regLinearIosqDb), tag);

	u64 start = timerMs();
	for (;;) {
		dmaRmb();
		volatile struct nvmeCqe *e = &q.cqes[q.head];
		if ((e->status & 1) == q.phase)
			break;
		if (timerMs() - start >= cmdTimeoutMs) {
			printf("ans: command 0x%02x timed out (csts 0x%08x)\n",
			       c.opcode, read32(gBase + regCsts));
			return false;
		}
		pollFirmware();
	}
	dmaRmb();
	struct nvmeCqe e = q.cqes[q.head];
	write32(gBase + regTcbInval, e.tag);
	if (read32(gBase + regTcbStat))
		printf("ans: TCB %u invalidation failed\n", e.tag);
	if (++q.head == depth) {
		q.head = 0;
		q.phase ^= 1;
	}
	write32(gBase + (q.admin ? regAcqDb : regIocqDb), q.head);

	if (e.tag != tag)
		printf("ans: completion for tag %u\n", e.tag);
	if (e.status >> 1) {
		printf("ans: command 0x%02x failed, status 0x%x\n", c.opcode,
		       e.status >> 1);
		return false;
	}
	if (result)
		*result = e.result;
	return true;
}

struct nvmeCmd admin(u8 op)
{
	struct nvmeCmd c;
	memset(&c, 0, sizeof(c));
	c.opcode = op;
	return c;
}

void ctrlDown(void)
{
	u32 cc = read32(gBase + regCc);
	if (!(cc & ccEn))
		return;
	write32(gBase + regCc, (cc & ~ccShnMask) | ccShnNormal);
	if (!waitCsts(3u << 2, cstsShstDone, 5000))
		printf("ans: controller shutdown timed out\n");
	write32(gBase + regCc, read32(gBase + regCc) & ~ccEn);
	if (!waitCsts(cstsRdy, 0, 1000))
		printf("ans: CSTS.RDY stays set\n");
}

void teardown(void)
{
	crumb(15);
	if (gIoQueues) {
		struct nvmeCmd c = admin(opDeleteSq);
		c.cdw10 = 1;
		exec(gAdmin, c);
		c = admin(opDeleteCq);
		c.cdw10 = 1;
		exec(gAdmin, c);
		gIoQueues = false;
	}
	ctrlDown();
	if (!rtkitSleep(gRtk))
		printf("ans: the coprocessor did not go to sleep\n");
	sartRelease(gSart);
	gOpen = false;
}

bool fail(const char *why, const char **out)
{
	printf("ans: %s\n", why);
	*out = why;
	return false;
}

} // namespace

extern "C" char _end[];

bool ansOpen(const struct bootArgs *ba, const char **why)
{
	const char *dummy;
	if (!why)
		why = &dummy;
	if (gOpen)
		return true;

	crumb(1);
	struct adt adt;
	if (!adtInit(&adt, (const void *)(uintptrT)baKvaToPa(ba, ba->deviceTree),
		     ba->deviceTreeSize))
		return fail("no device tree", why);
	const struct adtNodeHdr *node = adtFindByName(&adt, "ans");
	if (!node)
		return fail("no ans node", why);
	u64 asc = adtRegPa(&adt, node, adtParent(&adt, node), 0);
	gBase = adtRegPa(&adt, node, adtParent(&adt, node), 3);
	printf("ans: asc 0x%llx, nvme 0x%llx\n", asc, gBase);
	/* Only the j313's SoC is known: refuse any other layout rather
	 * than write registers somewhere else. */
	if (asc != t8103Asc || gBase != t8103Nvme)
		return fail("ANS registers are not where t8103.dtsi puts them",
			    why);

	/* A register of a domain that is off raises an SError: power the
	 * ANS up the way its ADT node lists it, then check the domains
	 * Linux's device tree names before any ANS or SART access. */
	crumb(2);
	struct pmgrAdt pm;
	bool pmOk = pmgrAdtInit(&pm, &adt) &&
		    pmgrAdtPowerEnable(&pm, &adt, "ans");
	struct pmgrDev pd;
	if (!pmgrInit(&pd, &adt))
		return fail("no pmgr", why);
	printf("ans: power %s; ans2 0x%08x, apcie 0x%08x, apcie_st 0x%08x\n",
	       pmOk ? "enabled" : "not enabled from the ADT",
	       pmgrRead(&pd, psAns2), pmgrRead(&pd, psApcie),
	       pmgrRead(&pd, psApcieSt));
	const u32 domains[] = { psApcie, psAns2, psApcieSt }; /* parents first */
	for (u32 d : domains)
		if (!pmgrDomainActive(&pd, d) && !pmgrPowerOn(&pd, d))
			printf("ans: domain 0x%x does not power on (0x%08x)\n", d,
			       pmgrRead(&pd, d));
	for (u32 d : domains)
		if (!pmgrDomainActive(&pd, d))
			return fail("the ANS power domains are off", why);

	crumb(3);
	if (!sartOpen(gSart, &adt, "sart-ans"))
		return fail("no usable sart-ans", why);

	/* Above iBoot's data and crab-boot's image, where kernels are
	 * loaded later (linux.cpp): free while the menu runs. */
	gPool = alignUp(ba->topOfKernelData, 0x200000ull);
	u64 imageEnd = alignUp((u64)(uintptrT)_end, 0x200000ull);
	if (gPool < imageEnd)
		gPool = imageEnd;
	if (gPool + poolSize > ba->physBase + ba->memSize)
		return fail("no RAM for the queues", why);
	printf("ans: pool 0x%llx\n", gPool);
	crumb(4);
	memset((void *)(uintptrT)gPool, 0, poolSize);
	gPoolNext = gPool + offRtkit;
	crumb(5);
	if (!sartAllow(gSart, gPool, poolSize))
		return fail("SART entry refused", why);
	queueInit(gAdmin, offAdmin, true);
	queueInit(gIo, offIo, false);

	crumb(6);
	printf("ans: cpu %s, boot status 0x%08x, cc 0x%08x, csts 0x%08x\n",
	       read32(asc + 0x44) & bit(4) ? "running" : "stopped",
	       read32(gBase + regBootStatus), read32(gBase + regCc),
	       read32(gBase + regCsts));

	crumb(7);
	if (!rtkitInit(gRtk, &adt, "ans", "ans", false, poolAlloc, nullptr)) {
		sartRelease(gSart);
		return fail("no ANS mailbox", why);
	}
	const char *rwhy = nullptr;
	crumb(8);
	if (!rtkitBoot(gRtk, &rwhy)) {
		printf("ans: rtkit: %s\n", rwhy);
		rtkitSleep(gRtk);
		sartRelease(gSart);
		return fail("the ANS firmware did not answer", why);
	}
	gOpen = true;

	crumb(9);
	u64 start = timerMs();
	while (read32(gBase + regBootStatus) != bootStatusOk) {
		if (timerMs() - start >= 1000) {
			teardown();
			return fail("ANS did not finish booting", why);
		}
		pollFirmware();
	}

	crumb(10);
	write32(gBase + regLinearSq, read32(gBase + regLinearSq) | bit(0));
	write32(gBase + regMaxPend, (depth - 1) << 16 | (depth - 1));
	write32(gBase + regNumTcbs, depth - 1);
	write64Split(gBase + regAsqTcb, (u64)(uintptrT)gAdmin.tcbs);
	write64Split(gBase + regIosqTcb, (u64)(uintptrT)gIo.tcbs);

	/* The controller iBoot used: disable, then our admin queue. */
	write32(gBase + regCc, read32(gBase + regCc) & ~ccEn);
	if (!waitCsts(cstsRdy, 0, 1000)) {
		teardown();
		return fail("controller did not disable", why);
	}
	write32(gBase + regAqa, (depth - 1) << 16 | (depth - 1));
	write64Split(gBase + regAsq, (u64)(uintptrT)gAdmin.cmds);
	write64Split(gBase + regAcq, (u64)(uintptrT)gAdmin.cqes);
	write32(gBase + regCc, ccQueueEntries | ccEn);
	if (!waitCsts(cstsRdy, cstsRdy, 5000) ||
	    (read32(gBase + regCsts) & cstsCfs)) {
		teardown();
		return fail("controller did not become ready", why);
	}
	printf("ans: controller ready, cap 0x%08x%08x\n",
	       read32(gBase + regCap + 4), read32(gBase + regCap));

	crumb(11);
	/* Identify namespace 1: size and block size. */
	u8 *id = at<u8>(offData);
	struct nvmeCmd c = admin(opIdentify);
	c.nsid = nsid;
	c.prp1 = (u64)(uintptrT)id;
	c.cdw10 = 0; /* CNS 0: namespace */
	if (!exec(gAdmin, c)) {
		teardown();
		return fail("identify failed", why);
	}
	dmaRmb();
	u64 nsze = 0;
	for (u32 i = 0; i < 8; i++)
		nsze |= (u64)id[i] << (8 * i);
	u32 fmt = id[26] & 0xf;
	u32 lbads = id[128 + 4 * fmt + 2];
	gBlocks = nsze;
	gBlockSize = lbads < 32 ? 1u << lbads : 0;
	printf("ans: namespace 1: %llu blocks of %u bytes\n", gBlocks,
	       gBlockSize);
	if (gBlockSize != 4096 || !gBlocks) {
		teardown();
		return fail("unexpected block size", why);
	}

	crumb(12);
	c = admin(opCreateCq);
	c.prp1 = (u64)(uintptrT)gIo.cqes;
	c.cdw10 = 1 | (depth - 1) << 16;
	c.cdw11 = queueContiguous;
	if (!exec(gAdmin, c)) {
		teardown();
		return fail("create I/O completion queue failed", why);
	}
	c = admin(opCreateSq);
	c.prp1 = (u64)(uintptrT)gIo.cmds;
	c.cdw10 = 1 | (depth - 1) << 16;
	c.cdw11 = queueContiguous | 1u << 16;
	if (!exec(gAdmin, c)) {
		struct nvmeCmd d = admin(opDeleteCq);
		d.cdw10 = 1;
		exec(gAdmin, d);
		teardown();
		return fail("create I/O submission queue failed", why);
	}
	gIoQueues = true;
	printf("ans: ready\n");
	return true;
}

u32 ansBlockSize(void)
{
	return gBlockSize;
}

u64 ansBlocks(void)
{
	return gBlocks;
}

bool ansRead(void *, u64 lba, u32 count, u8 *buf)
{
	if (!gOpen || !gIoQueues)
		return false;
	u8 *bounce = at<u8>(offData);
	for (u32 i = 0; i < count; i++) {
		if (lba + i >= gBlocks)
			return false;
		struct nvmeCmd c = admin(opRead);
		c.nsid = nsid;
		c.prp1 = (u64)(uintptrT)bounce;
		c.cdw10 = (u32)(lba + i);
		c.cdw11 = (u32)((lba + i) >> 32);
		c.cdw12 = 0; /* one block (0-based count) */
		if (!exec(gIo, c))
			return false;
		dmaRmb();
		memcpy(buf + (u64)i * gBlockSize, bounce, gBlockSize);
	}
	return true;
}

void ansClose(void)
{
	if (!gOpen)
		return;
	teardown();
	printf("ans: closed\n");
}
