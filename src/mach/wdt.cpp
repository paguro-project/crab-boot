// SPDX-License-Identifier: GPL-2.0
/*
 * Apple SoC watchdog.
 *
 * Sources (mainline Linux):
 *  - address: arch/arm64/boot/dts/apple/t8103.dtsi, watchdog@23d2b0000
 *  - registers: drivers/watchdog/appleWdt.c. The block holds three
 *    watchdogs; WD0 "resets the machine to recovery mode", WD1 and WD2
 *    trigger a normal reset. Each one resets the machine when
 *    CTRL.RESET_EN is set and CUR_TIME >= BITE_TIME.
 *
 * If iBoot leaves one armed and the payload never services it, the Mac
 * reboots a few seconds after handoff, and repeated failures end in
 * recovery mode. The address is hard-coded for T8103 for now; it should
 * come from the ADT (/arm-io/wdt) once arm-io ranges are parsed (M1).
 */

#include "wdt.h"
#include "printf.h"
#include "sysreg.h"

constexpr u64 t8103WdtBase = 0x23d2b0000ull;

inline constexpr u32 wdtCurTime(u32 n)
{
	return 0x10 * n + 0x00;
}
inline constexpr u32 wdtBiteTime(u32 n)
{
	return 0x10 * n + 0x04;
}
inline constexpr u32 wdtCtrl(u32 n)
{
	return 0x10 * n + 0x0c;
}

[[maybe_unused]] constexpr u32 wdtCtrlIrqEn = (1u << 0);
[[maybe_unused]] constexpr u32 wdtCtrlIrqStat = (1u << 1);
constexpr u32 wdtCtrlResetEn = (1u << 2);

constexpr u32 midrImplementerApple = 0x61;

static inline u32 rd32(u64 addr)
{
	return *(volatile u32 *)(uintptrT)addr;
}

static inline void wr32(u64 addr, u32 v)
{
	*(volatile u32 *)(uintptrT)addr = v;
}

static bool isAppleCpu(void)
{
	return ((readSysreg(Sysreg::midrEl1) >> 24) & 0xff) == midrImplementerApple;
}

void wdtDisable(struct wdtState *before)
{
	before->touched = false;
	if (!isAppleCpu())
		return;

	for (u32 n = 0; n < wdtCount; n++) {
		before->cur[n] = rd32(t8103WdtBase + wdtCurTime(n));
		before->bite[n] = rd32(t8103WdtBase + wdtBiteTime(n));
		before->ctrl[n] = rd32(t8103WdtBase + wdtCtrl(n));
	}
	for (u32 n = 0; n < wdtCount; n++)
		wr32(t8103WdtBase + wdtCtrl(n), 0);
	__asm__ volatile("dsb sy" ::: "memory");
	before->touched = true;
}

void wdtPrint(const struct wdtState *before)
{
	if (!before->touched) {
		printf("watchdog: not touched (not an Apple CPU)\n");
		return;
	}
	printf("watchdog @ 0x%llx, state left by iBoot (now disabled):\n",
	       t8103WdtBase);
	for (u32 n = 0; n < wdtCount; n++)
		printf("  WD%d ctrl 0x%08x (%s) cur 0x%08x bite 0x%08x\n", n,
		       before->ctrl[n],
		       before->ctrl[n] & wdtCtrlResetEn ? "ARMED" : "off",
		       before->cur[n], before->bite[n]);
}

void wdtRestart(void)
{
	if (!isAppleCpu())
		halt(); /* QEMU: no watchdog block there */
	/* WD1: reset enabled, bite at 0, counter back to 0. */
	wr32(t8103WdtBase + wdtCtrl(1), wdtCtrlResetEn);
	wr32(t8103WdtBase + wdtBiteTime(1), 0);
	wr32(t8103WdtBase + wdtCurTime(1), 0);
	(void)rd32(t8103WdtBase + wdtCurTime(1));
	/* "it can take up to ~120-125ms until the SoC is actually reset"
	 * (apple_wdt.c). */
	u64 start = timerMs();
	while (timerMs() - start < 1000)
		;
	halt();
}
