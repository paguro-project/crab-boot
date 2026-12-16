// SPDX-License-Identifier: GPL-2.0
/*
 * Apple SoC watchdog.
 *
 * Sources (mainline Linux):
 *  - address: arch/arm64/boot/dts/apple/t8103.dtsi, watchdog@23d2b0000
 *  - registers: drivers/watchdog/apple_wdt.c. The block holds three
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

#define T8103_WDT_BASE 0x23d2b0000ull

#define WDT_CUR_TIME(n)  (0x10 * (n) + 0x00)
#define WDT_BITE_TIME(n) (0x10 * (n) + 0x04)
#define WDT_CTRL(n)      (0x10 * (n) + 0x0c)

#define WDT_CTRL_IRQ_EN   (1u << 0)
#define WDT_CTRL_IRQ_STAT (1u << 1)
#define WDT_CTRL_RESET_EN (1u << 2)

#define MIDR_IMPLEMENTER_APPLE 0x61

static inline u32 rd32(u64 addr)
{
	return *(volatile u32 *)(uintptr_t)addr;
}

static inline void wr32(u64 addr, u32 v)
{
	*(volatile u32 *)(uintptr_t)addr = v;
}

static bool is_apple_cpu(void)
{
	return ((read_sysreg(MIDR_EL1) >> 24) & 0xff) == MIDR_IMPLEMENTER_APPLE;
}

void wdt_disable(struct wdt_state *before)
{
	before->touched = false;
	if (!is_apple_cpu())
		return;

	for (int n = 0; n < WDT_COUNT; n++) {
		before->cur[n] = rd32(T8103_WDT_BASE + WDT_CUR_TIME(n));
		before->bite[n] = rd32(T8103_WDT_BASE + WDT_BITE_TIME(n));
		before->ctrl[n] = rd32(T8103_WDT_BASE + WDT_CTRL(n));
	}
	for (int n = 0; n < WDT_COUNT; n++)
		wr32(T8103_WDT_BASE + WDT_CTRL(n), 0);
	__asm__ volatile("dsb sy" ::: "memory");
	before->touched = true;
}

void wdt_print(const struct wdt_state *before)
{
	if (!before->touched) {
		printf("watchdog: not touched (not an Apple CPU)\n");
		return;
	}
	printf("watchdog @ 0x%llx, state left by iBoot (now disabled):\n",
	       T8103_WDT_BASE);
	for (int n = 0; n < WDT_COUNT; n++)
		printf("  WD%d ctrl 0x%08x (%s) cur 0x%08x bite 0x%08x\n", n,
		       before->ctrl[n],
		       before->ctrl[n] & WDT_CTRL_RESET_EN ? "ARMED" : "off",
		       before->cur[n], before->bite[n]);
}
