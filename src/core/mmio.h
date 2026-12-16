/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CRAB_MMIO_H
#define CRAB_MMIO_H

#include "types.h"

/*
 * MMIO accessors. With the MMU off every access is Device memory
 * (nGnRnE), so registers and DMA rings need no cache maintenance; the
 * barriers are kept as documentation of the ordering the protocols
 * require (see hardware observation, which does the same).
 */
static inline u32 read32(u64 addr)
{
	return *(const volatile u32 *)(uintptr_t)addr;
}

static inline void write32(u64 addr, u32 v)
{
	*(volatile u32 *)(uintptr_t)addr = v;
}

static inline u64 read64(u64 addr)
{
	return *(const volatile u64 *)(uintptr_t)addr;
}

static inline void write64(u64 addr, u64 v)
{
	*(volatile u64 *)(uintptr_t)addr = v;
}

static inline void dma_rmb(void)
{
	/* Device memory does not reorder accesses. */
}

static inline void dma_wmb(void)
{
	/* Device memory does not reorder accesses. */
}

#endif