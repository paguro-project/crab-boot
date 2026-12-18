// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/* AArch64 system registers this bootloader touches. The MRS/MSR encoding
 * is spelled out per register instead of a stringifying macro, so the
 * register list is a type-checked enum. */
enum class Sysreg : u32 {
	currentEl,
	midrEl1,
	mpidrEl1,
	sctlrEl1,
	sctlrEl2,
	hcrEl2,
	cntfrqEl0,
	cntpctEl0,
	esrEl1,
	esrEl2,
	elrEl1,
	elrEl2,
	farEl1,
	farEl2,
	spsrEl1,
	spsrEl2,
};

inline u64 readSysreg(Sysreg r)
{
	u64 v;
	switch (r) {
	case Sysreg::currentEl:
		__asm__ volatile("mrs %0, CurrentEL" : "=r"(v));
		break;
	case Sysreg::midrEl1:
		__asm__ volatile("mrs %0, MIDR_EL1" : "=r"(v));
		break;
	case Sysreg::mpidrEl1:
		__asm__ volatile("mrs %0, MPIDR_EL1" : "=r"(v));
		break;
	case Sysreg::sctlrEl1:
		__asm__ volatile("mrs %0, SCTLR_EL1" : "=r"(v));
		break;
	case Sysreg::sctlrEl2:
		__asm__ volatile("mrs %0, SCTLR_EL2" : "=r"(v));
		break;
	case Sysreg::hcrEl2:
		__asm__ volatile("mrs %0, HCR_EL2" : "=r"(v));
		break;
	case Sysreg::cntfrqEl0:
		__asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(v));
		break;
	case Sysreg::cntpctEl0:
		__asm__ volatile("mrs %0, CNTPCT_EL0" : "=r"(v));
		break;
	case Sysreg::esrEl1:
		__asm__ volatile("mrs %0, ESR_EL1" : "=r"(v));
		break;
	case Sysreg::esrEl2:
		__asm__ volatile("mrs %0, ESR_EL2" : "=r"(v));
		break;
	case Sysreg::elrEl1:
		__asm__ volatile("mrs %0, ELR_EL1" : "=r"(v));
		break;
	case Sysreg::elrEl2:
		__asm__ volatile("mrs %0, ELR_EL2" : "=r"(v));
		break;
	case Sysreg::farEl1:
		__asm__ volatile("mrs %0, FAR_EL1" : "=r"(v));
		break;
	case Sysreg::farEl2:
		__asm__ volatile("mrs %0, FAR_EL2" : "=r"(v));
		break;
	case Sysreg::spsrEl1:
		__asm__ volatile("mrs %0, SPSR_EL1" : "=r"(v));
		break;
	case Sysreg::spsrEl2:
		__asm__ volatile("mrs %0, SPSR_EL2" : "=r"(v));
		break;
	}
	return v;
}

/* Milliseconds from the generic timer (CNTPCT / CNTFRQ is seconds). */
inline u64 timerMs()
{
	return readSysreg(Sysreg::cntpctEl0) * 1000 /
	       readSysreg(Sysreg::cntfrqEl0);
}

inline u32 currentEl()
{
	return (readSysreg(Sysreg::currentEl) >> 2) & 3;
}

[[noreturn]] inline void halt()
{
	for (;;)
		__asm__ volatile("wfe");
}