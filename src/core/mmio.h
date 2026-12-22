// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/*
 * MMIO accessors. With the MMU off every access is Device memory
 * (nGnRnE) and nothing is reordered. A Qt build also runs this code with
 * the MMU on (src/qt/runtime): registers stay Device memory, but
 * crab-boot's data, DMA rings and buffers included, is Normal
 * non-cacheable memory there, which the CPU may reorder against the
 * register accesses; the DMA barriers order them.
 */
inline u32 read32(u64 addr)
{
	return *(const volatile u32 *)(uintptrT)addr;
}

inline void write32(u64 addr, u32 v)
{
	*(volatile u32 *)(uintptrT)addr = v;
}

inline u64 read64(u64 addr)
{
	return *(const volatile u64 *)(uintptrT)addr;
}

inline void write64(u64 addr, u64 v)
{
	*(volatile u64 *)(uintptrT)addr = v;
}

/* Reads of a descriptor the device handed over (its ownership bit seen
 * first) come after that check. */
inline void dmaRmb()
{
	asm volatile("dsb ld" ::: "memory");
}

/* Descriptor and buffer writes reach memory before the device is told
 * about them (ownership bit, doorbell register). */
inline void dmaWmb()
{
	asm volatile("dsb st" ::: "memory");
}