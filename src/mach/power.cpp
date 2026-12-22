// SPDX-License-Identifier: GPL-2.0
/*
 * Power off and restart (power.h).
 *
 * PMU scratch cells, linux arch/arm64/boot/dts/apple/t8103.dtsi
 * (pmic@f, "apple,spmi-nvmem" fixed layout): boot-stage@9f01 (one
 * byte), shutdown-flag@9f0f bit 3. drivers/nvmem/apple-spmi-nvmem.c
 * reaches them with 16-bit SPMI extended register accesses. The base
 * 0x9f00 is the PMU's "info-leg__scrpad" in the ADT, whose primary PMU
 * is the "pmu,spmi" child of a nub-spmi node with "is-primary" = 1; it
 * is only printed: like Linux, the bus and the cells are those of
 * t8103.dtsi, and a failed cell write is logged, not fatal.
 *
 * Boot stages (macsmc-reboot.c enum boot_stage): 0x00 clean shutdown,
 * 0x2f bootloader done, 0x30 kernel started.
 */
#include "power.h"

#include "adt.h"
#include "printf.h"
#include "smc.h"
#include "spmi.h"
#include "string.h"
#include "sysreg.h"
#include "wdt.h"

namespace {

constexpr u8 pmuSid = 0xf;              /* pmic@f */
constexpr u16 pmuScratch = 0x9f00;      /* info-leg__scrpad */
constexpr u16 cellBootStage = pmuScratch + 0x1;
constexpr u16 cellShutdownFlag = pmuScratch + 0xf;
constexpr u8 shutdownFlagBit = 1u << 3;
constexpr u8 bootStageShutdown = 0x00;

struct pmuFind {
	const struct adt *adt;
	const struct adtNodeHdr *pmu;
};

bool isPrimaryPmu(const struct adt *adt, const struct adtNodeHdr *n)
{
	const struct adtProp *c = adtGetProp(adt, n, "compatible");
	if (!c || !(blobContains(c->value, c->length, "pmu,spmi") ||
		    blobContains(c->value, c->length, "pmu,d2422") ||
		    blobContains(c->value, c->length, "pmu,d2449")))
		return false;
	return adtGetU32(adt, n, "is-primary", 0) == 1;
}

bool findPmuCb(const struct adtNodeHdr *n, void *ctx)
{
	auto *f = static_cast<struct pmuFind *>(ctx);
	if (isPrimaryPmu(f->adt, n)) {
		f->pmu = n;
		return false;
	}
	return adtForEachChild(f->adt, n, findPmuCb, ctx);
}

struct pmu {
	struct spmiDev bus;
};

/* t8103.dtsi: nub_spmi: spmi@23d0d9300, the bus of pmic@f. */
constexpr u64 t8103Spmi = 0x23d0d9300ull;

/* The bus and PMU of Linux's device tree. The ADT's primary PMU is
 * printed next to it for comparison, but decides nothing: Linux does not
 * look at the ADT either. */
struct pmu pmuOpen(const struct adt *adt)
{
	struct pmu p = {};
	struct pmuFind f = { adt, nullptr };
	adtForEachChild(adt, adtRoot(adt), findPmuCb, &f);
	if (f.pmu) {
		u64 bus = adtRegPa(adt, adtParent(adt, f.pmu),
				   adtParent(adt, adtParent(adt, f.pmu)), 0);
		printf("power: ADT primary PMU: slave %u, scratch 0x%x, bus "
		       "0x%llx\n",
		       adtGetU32(adt, f.pmu, "reg", ~0u),
		       adtGetU32(adt, f.pmu, "info-leg__scrpad", ~0u), bus);
	} else {
		printf("power: no primary PMU in the ADT\n");
	}
	spmiOpenBase(p.bus, t8103Spmi);
	return p;
}

/* nvmem_cell_write of one byte; a failure is only logged, as
 * macsmc-reboot.c does. */
void pmuWrite(struct pmu &p, u16 cell, u8 v)
{
	u8 back = 0;
	bool w = spmiWriteLong(p.bus, pmuSid, cell, &v, 1);
	bool r = spmiReadLong(p.bus, pmuSid, cell, &back, 1);
	printf("power: PMU 0x%04x <- 0x%02x: %s, reads 0x%02x%s\n", cell, v,
	       w ? "sent" : "no reply", back, r ? "" : " (read failed)");
}

/* macsmc_reboot_notify: boot_stage = clean shutdown; shutdown_flag set
 * (stay off) or cleared, keeping the cell's other bits. */
void pmuPrepare(struct pmu &p, bool stayOff)
{
	u8 flags = 0, stage = 0;
	bool fr = spmiReadLong(p.bus, pmuSid, cellShutdownFlag, &flags, 1);
	bool sr = spmiReadLong(p.bus, pmuSid, cellBootStage, &stage, 1);
	printf("power: PMU boot stage 0x%02x%s, flags 0x%02x%s\n", stage,
	       sr ? "" : " (read failed)", flags, fr ? "" : " (read failed)");
	pmuWrite(p, cellBootStage, bootStageShutdown);
	u8 want = stayOff ? (u8)(flags | shutdownFlagBit)
			  : (u8)(flags & ~shutdownFlagBit);
	pmuWrite(p, cellShutdownFlag, want);
}

/* The SMC acted when the CPU stops here: wait for it. */
void settle(void)
{
	u64 start = timerMs();
	while (timerMs() - start < 1000)
		;
}

const char *goDown(const struct bootArgs *ba, bool stayOff)
{
	struct adt adt;
	if (!adtInit(&adt, (const void *)(uintptrT)baKvaToPa(ba, ba->deviceTree),
		     ba->deviceTreeSize))
		return "The device tree from iBoot is not readable.";

	const char *why = nullptr;
	bool smc = smcOpen(&adt, &why);
	if (!smc)
		printf("power: SMC: %s\n", why);

	/* The warning first: "On the Mac Mini, this will turn off the LED
	 * for power off" (macsmc-reboot.c). */
	if (smc && !smcWriteU32(smcKey("MBSE"),
				smcKey(stayOff ? "offw" : "rest")))
		printf("power: the SMC did not take the warning\n");

	struct pmu p = pmuOpen(&adt);
	pmuPrepare(p, stayOff);

	if (stayOff) {
		if (!smc)
			return "The SMC does not answer: hold the power button "
			       "to turn the Mac off.";
		/* Without the flag, off1 restarts instead (macsmc-reboot.c). */
		printf("power: off\n");
		if (smcWriteU32(smcKey("MBSE"), smcKey("off1")))
			settle();
		smcClose();
		return "The SMC did not turn the Mac off.";
	}

	printf("power: restart\n");
	if (smc && smcWriteU32(smcKey("MBSE"), smcKey("phra")))
		settle();
	/* No SMC, or it did not act: WD1 resets the SoC. */
	printf("power: restarting through the watchdog\n");
	wdtRestart();
}

} // namespace

const char *powerOff(const struct bootArgs *ba)
{
	return goDown(ba, true);
}

const char *powerRestart(const struct bootArgs *ba)
{
	return goDown(ba, false);
}
