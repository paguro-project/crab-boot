// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "entries.h"
#include "linux.h"
#include "types.h"

/*
 * The external drive (USB mass storage), only ever read: its partition
 * table, the kernels on its FAT partitions (Boot Loader Specification
 * entries, or kernel images by name) and loading one of them. Prints to
 * the verbose console.
 */

struct bootArgs;
class Xhci;

/* From the USB enumeration: identify the drive and read what it holds.
 * Returns null, or why the drive is not usable. */
const char *driveAttach(Xhci &usb, u8 slot, u8 iface, s32 in, s32 out);
/* The device on `slot` was unplugged: true if it was the drive. */
bool driveRelease(u8 slot);
bool driveReady(void);

/* Reads the partition table and the kernels again and describes them
 * for the menu scan; false when there is no drive. */
bool driveView(struct driveView &out);
u32 driveKernelCount(void);

/* Raw block access for the APFS scan (macos.h): the reader, its context,
 * the block size and the partition table; false without a drive or a
 * valid table. */
bool driveBlocks(gptReadFn *read, void **ctx, u32 *blockSize,
		 const struct gptTable **table);
const char *driveKernelTitle(u32 ref);

/*
 * Reads kernel `ref` (of the last driveView) with its device tree and
 * initrd into RAM between loadStart and loadEnd (see linuxLoad). On
 * failure says why with menuNotice and returns false.
 */
bool driveLoadKernel(const struct bootArgs *ba, u32 ref, u64 loadStart,
		     u64 loadEnd, struct linuxLayout &l, linuxStatusFn status);
