/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Layout of the boot_args structure that iBoot hands to the kernel in x0.
 *
 * Source: Apple's open-source XNU, pexpert/pexpert/arm64/boot.h (APSL-2.0),
 * re-declared here from the public field list. Only the fields up to
 * CommandLine are relied upon: the length of CommandLine comes from a
 * private iBoot header (IBOOT_MAX_ENV_VAR_DATA_SIZE), so the fields that
 * follow it (bootFlags, memSizeActual) have no fixed offset known to us.
 */
#ifndef CRAB_BOOT_ARGS_H
#define CRAB_BOOT_ARGS_H

#include "types.h"

struct boot_video {
	u64 base;      /* v_baseAddr: physical; low 2 bits are flags */
	u64 display;   /* v_display */
	u64 row_bytes; /* v_rowBytes */
	u64 width;     /* v_width */
	u64 height;    /* v_height */
	u64 depth;     /* v_depth: bits per pixel in the low byte, plus flags */
};

struct boot_args {
	u16 revision;
	u16 version;
	u64 virt_base;
	u64 phys_base;
	u64 mem_size;
	u64 top_of_kernel_data;
	struct boot_video video;
	u32 machine_type;
	u64 device_tree;     /* kernel virtual address of the ADT */
	u32 device_tree_size;
	char cmdline[];      /* length not known, see above */
};

_Static_assert(offsetof(struct boot_args, virt_base) == 8, "boot_args layout");
_Static_assert(offsetof(struct boot_args, video) == 40, "boot_args layout");
_Static_assert(offsetof(struct boot_args, machine_type) == 88, "boot_args layout");
_Static_assert(offsetof(struct boot_args, device_tree) == 96, "boot_args layout");
_Static_assert(offsetof(struct boot_args, device_tree_size) == 104, "boot_args layout");
_Static_assert(offsetof(struct boot_args, cmdline) == 108, "boot_args layout");

/* Same translation XNU's start.s uses: KVA = PA - physBase + virtBase. */
static inline u64 ba_kva_to_pa(const struct boot_args *ba, u64 kva)
{
	return kva - ba->virt_base + ba->phys_base;
}

#endif
