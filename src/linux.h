/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CRAB_LINUX_H
#define CRAB_LINUX_H

#include "boot_args.h"
#include "types.h"

/* Where the payload pieces go in RAM (filled by linux_prepare). */
struct linux_layout {
	u64 ram_base, ram_end;
	u64 kernel, kernel_size;   /* load address, Image header image_size */
	u64 dtb, dtb_size;
	u64 initrd, initrd_size;
	u64 rsv_base, rsv_size;    /* RAM kept away from Linux */
};

/* True if this build carries a stage 1 Linux payload. */
bool linux_present(void);

/*
 * Copies the kernel, device tree and initramfs to their place and fills in
 * the device tree. On failure returns false and sets *err.
 */
bool linux_prepare(const struct boot_args *ba, const char *cmdline,
		   struct linux_layout *l, const char **err);

/* Hands over to Linux (arm64 booting protocol). Does not return. */
__noreturn void linux_start(const struct linux_layout *l);

#endif
