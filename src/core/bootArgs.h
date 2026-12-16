// SPDX-License-Identifier: GPL-2.0
/*
 * Layout of the bootArgs structure that iBoot hands to the kernel in x0.
 *
 * Source: Apple's open-source XNU, pexpert/pexpert/arm64/boot.h (APSL-2.0),
 * re-declared here from the public field list. Only the fields up to
 * CommandLine are relied upon: the length of CommandLine comes from a
 * private iBoot header (IBOOT_MAX_ENV_VAR_DATA_SIZE), so the fields that
 * follow it (bootFlags, memSizeActual) have no fixed offset known to us.
 */
#pragma once

#include "types.h"

struct bootVideo {
	u64 base;      /* v_baseAddr: physical; low 2 bits are flags */
	u64 display;   /* vDisplay */
	u64 rowBytes;  /* v_rowBytes */
	u64 width;     /* vWidth */
	u64 height;    /* vHeight */
	u64 depth;     /* vDepth: bits per pixel in the low byte, plus flags */
};

struct bootArgs {
	u16 revision;
	u16 version;
	u64 virtBase;
	u64 physBase;
	u64 memSize;
	u64 topOfKernelData;
	struct bootVideo video;
	u32 machineType;
	u64 deviceTree; /* kernel virtual address of the ADT */
	u32 deviceTreeSize;
	char cmdline[]; /* length not known, see above */
};

static_assert(__builtin_offsetof(struct bootArgs, virtBase) == 8,
	      "bootArgs layout");
static_assert(__builtin_offsetof(struct bootArgs, video) == 40,
	      "bootArgs layout");
static_assert(__builtin_offsetof(struct bootArgs, machineType) == 88,
	      "bootArgs layout");
static_assert(__builtin_offsetof(struct bootArgs, deviceTree) == 96,
	      "bootArgs layout");
static_assert(__builtin_offsetof(struct bootArgs, deviceTreeSize) == 104,
	      "bootArgs layout");
static_assert(__builtin_offsetof(struct bootArgs, cmdline) == 108,
	      "bootArgs layout");

/* Same translation XNU's start.s uses: KVA = PA - physBase + virtBase. */
inline u64 baKvaToPa(const struct bootArgs *ba, u64 kva)
{
	return kva - ba->virtBase + ba->physBase;
}