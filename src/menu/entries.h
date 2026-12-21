// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "bls.h"
#include "gpt.h"
#include "types.h"

/*
 * What the boot menu lists. crab-boot only finds and shows systems: it
 * loads nothing and writes nothing (no NVRAM, no disk writes).
 *
 * - kernel: a Linux kernel found on the external drive: a Boot Loader
 *   Specification entry on a FAT partition, or a kernel image found by
 *   its file name.
 * - macos: the unmodified macOS. crab-boot cannot start it (iBoot and the
 *   Secure Enclave only start macOS through Apple's own boot chain), so
 *   the entry explains how to reach Apple's startup picker.
 */
enum class EntryKind : u8 {
	kernel = 1,
	macos = 2,
};

struct bootEntry {
	EntryKind kind;
	u32 ref; /* kernel: index in driveView::kernels */
	char title[64];
	char detail[96]; /* where it was found, short: shown under the icon */
};

constexpr u32 bootMaxEntries = 8;

struct bootScan {
	struct bootEntry entries[bootMaxEntries];
	u32 count;
	bool diskFound;   /* the external SSD answered */
	char notice[128]; /* why no kernel is listed; empty when some are */
	char hint[192];   /* what the user can do about it */
	bool warn;        /* the notice is a problem, not information */
};

/* What the USB layer found on the external drive, for the scan. */
struct driveView {
	const char *vendor, *product;
	u64 bytes;
	GptStatus gpt;
	const struct gptTable *table; /* valid when gpt == ok */
	const struct blsEntry *kernels; /* found on its FAT partitions */
	u32 kernelCount;
	const char *partNote; /* what each partition held, for the notice */
};

/*
 * Fills `out` with the kernels found on the external drive followed by
 * the macOS entry. `drive` is null when no drive answered. `demo` adds a
 * fixed set of fake kernels, to exercise the menu under QEMU.
 * `noDriveDetail`, when set, replaces the hint under a missing drive.
 */
void bootScanRun(struct bootScan &out, bool demo,
		 const struct driveView *drive, const char *noDriveReason,
		 const char *noDriveDetail = nullptr);
