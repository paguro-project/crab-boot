// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "bootArgs.h"
#include "bls.h"
#include "fat.h"
#include "types.h"

/*
 * E5: starting a Linux kernel found on the external drive, following
 * Documentation/arch/arm64/booting.rst (mainline Linux). The Image, the
 * device tree and the optional initrd are read from the FAT partition
 * of the entry straight into their final place in RAM, the device tree
 * gets memory, /chosen and the framebuffer, and the kernel is entered
 * with x0 = dtb. Nothing is written to the drive or to NVRAM.
 */

struct linuxLayout {
	u64 ramBase, ramEnd;     /* RAM handed to Linux (iBoot's range) */
	u64 kernel, kernelSize;  /* load address; image_size from the header */
	u64 dtb, dtbSize;        /* with room for the fix-ups */
	u64 initrd, initrdSize;  /* 0 size if the entry has none */
	u64 rsvBase, rsvSize;    /* kept from Linux: iBoot data and crab-boot */
};

/* Progress while loading: what is being read and how far. */
using linuxStatusFn = void (*)(const char *what, u32 done, u32 total);

/*
 * Reads the entry's files from `v` and prepares the device tree.
 * `crabEnd` is the first byte above crab-boot's image: nothing may be
 * loaded below it. `loadEnd`, when not 0, is the first byte that must
 * stay untouched above (memory still in use while loading). On failure
 * returns false with *err set; the machine is untouched apart from RAM
 * above topOfKernelData.
 */
bool linuxLoad(const struct bootArgs *ba, u64 crabEnd, u64 loadEnd,
	       const struct fatVolume &v, const struct blsEntry &e,
	       struct linuxLayout &l, linuxStatusFn status, const char **err);

/* The command line given to the kernel by the last linuxLoad: the
 * entry's options plus maxcpus=1, pd_ignore_unused and clk_ignore_unused
 * when missing (see linux.cpp). */
const char *linuxBootArgs();

/* What the last linuxLoad did beyond the files (USB-C PHY tunables),
 * empty if nothing to say. */
const char *linuxNote();

/* Enters the kernel (DAIF masked, MMU off, x0 = dtb). Devices crab-boot
 * started must be stopped first. Does not return. */
[[noreturn]] void linuxStart(const struct linuxLayout &l);
