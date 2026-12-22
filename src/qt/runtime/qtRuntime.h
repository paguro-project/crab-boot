// SPDX-License-Identifier: GPL-2.0
/*
 * Run-time environment for the Qt side of the image (docs/QT.md).
 *
 * crab-boot runs with the MMU off. Qt needs ordinary memory: cacheable,
 * unaligned accesses allowed, FP/SIMD on, a heap, thread-local storage
 * and its static constructors run. qtRuntimeCall() provides all of that
 * for the duration of one call and puts the machine back the way crab-boot
 * expects it afterwards (MMU off), for the kernel start.
 */
#pragma once

#include "bootArgs.h"
#include "types.h"

/*
 * Sets the memory layout up: identity page tables, the Qt arena (heap,
 * stack, TLS) at the top of RAM. Once, before the first qtRuntimeCall.
 * Returns false (and says why on the console) when the CPU lacks what the
 * tables need.
 */
bool qtRuntimeInit(const struct bootArgs *ba);

/*
 * Calls fn(arg) on the Qt stack with the MMU and caches on, then cleans
 * the caches and turns the MMU off again. The first call also sets up TLS
 * and runs the C++ static constructors. fn may call back into crab-boot
 * code (the whole boot, drivers and kernel loading included): its data
 * and the RAM outside the image and the arena stay non-cacheable, so DMA
 * and the MMU-off world see the same memory, and the registers stay
 * Device memory (DMA ordering: mmio.h).
 */
s64 qtRuntimeCall(s64 (*fn)(void *), void *arg);

/* First byte of the arena (heap, Qt stack, TLS), 0 before
 * qtRuntimeInit: nothing may be loaded there while Qt runs. */
u64 qtRuntimeArenaBase(void);

/* Debug output of the Qt side (qDebug, stdio) goes here too when the
 * boot arguments name a PL011 UART: "crab-uart=0x9000000" (QEMU virt). */
void qtRuntimeSetUart(u64 base);
