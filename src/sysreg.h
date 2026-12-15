/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CRAB_SYSREG_H
#define CRAB_SYSREG_H

#include "types.h"

#define read_sysreg(r)                                                         \
	({                                                                     \
		u64 __v;                                                       \
		__asm__ volatile("mrs %0, " #r : "=r"(__v));                   \
		__v;                                                           \
	})

#define write_sysreg(v, r)                                                     \
	do {                                                                   \
		u64 __v = (u64)(v);                                            \
		__asm__ volatile("msr " #r ", %0" : : "r"(__v));               \
	} while (0)

static inline u32 current_el(void)
{
	return (read_sysreg(CurrentEL) >> 2) & 3;
}

static inline __noreturn void halt(void)
{
	for (;;)
		__asm__ volatile("wfe");
}

#endif
