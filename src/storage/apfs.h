// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "gpt.h"
#include "types.h"

/*
 * Just enough APFS to list the macOS installs of a container: the
 * container superblock (the newest valid copy in the checkpoint area),
 * its object map and each volume's superblock, for the volume name, role
 * and volume group. Read-only. Layouts: Apple's "Apple File System
 * Reference" (nx_superblock_t, omap_phys_t, btree_node_phys_t,
 * apfs_superblock_t), the offsets asahi-nvram asahi-bless/src/lib.rs
 * reads (scan_volume). Every object read has its Fletcher-64 checksum
 * checked.
 *
 * A macOS install is a volume group: a System volume and a Data volume
 * sharing a group UUID. That UUID, with the container's GPT partition
 * GUID, is what the NVRAM boot-volume names (macos.h).
 */

constexpr u32 apfsMaxGroups = 8;

struct apfsGroup {
	u8 uuid[16];   /* volume group UUID, as stored */
	char name[64]; /* the System volume's name (UTF-8) */
	bool hasSystem;
	u32 volumes;
};

enum class ApfsStatus : u8 {
	ok,
	ioError,
	notApfs,     /* no container superblock */
	badChecksum, /* an object failed its Fletcher-64 */
	unsupported, /* a block size or tree shape this reader skips */
};

const char *apfsStatusName(ApfsStatus s);

/* The container: `lbaCount` device blocks of `devBlockSize` from
 * `firstLba`, read through `read` (gpt.h). */
struct apfsSource {
	gptReadFn read;
	void *ctx;
	u32 devBlockSize;
	u64 firstLba;
	u64 lbaCount;
};

ApfsStatus apfsScan(const struct apfsSource &src, struct apfsGroup *out,
		    u32 max, u32 *count);
