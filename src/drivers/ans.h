// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "bootArgs.h"
#include "types.h"

/*
 * The internal SSD: NVMe behind Apple's ANS2 coprocessor (mainline
 * drivers/nvme/host/apple.c, docs/STORAGE.md section 3), read-only. The
 * queues, a bounce buffer and the buffers the ANS firmware asks for live
 * in 1 MiB of RAM above topOfKernelData, free until a kernel is loaded,
 * and allowed in the SART. ansClose puts the controller and the
 * coprocessor back to sleep: Linux's driver soft-resets and boots a
 * stopped ANS on its own.
 */

/* Brings the SSD up; false with `*why` when it does not come up. */
bool ansOpen(const struct bootArgs *ba, const char **why);

u32 ansBlockSize(void); /* bytes, 4096 */
u64 ansBlocks(void);    /* of namespace 1 */

/* Reads `count` blocks from `lba` (gpt.h gptReadFn: ctx unused). */
bool ansRead(void *ctx, u64 lba, u32 count, u8 *buf);

/* Deletes the I/O queues, shuts the controller down, sleeps the ANS. */
void ansClose(void);
