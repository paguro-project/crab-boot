// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "bootArgs.h"
#include "types.h"

/*
 * Starting macOS. crab-boot cannot start it itself: only iBoot and the
 * Secure Enclave can, through Apple's boot chain. What it can do is what
 * asahi-nvram asahi-bless does with --next: write the NVRAM system
 * variable "alt-boot-volume" (the volume iBoot starts once, on the next
 * boot, before going back to "boot-volume") and restart.
 *
 * The value names an APFS volume group:
 *   EF57347C-0000-AA11-AA11-00306543ECAC:<GPT partition GUID>:<VG UUID>
 * each GUID printed in upper case from its bytes as stored on disk
 * (asahi-bless set_boot_volume).
 *
 * Candidates are the macOS volume groups of the internal SSD's APFS
 * containers. The APFS containers of the external drive are read too,
 * only to recognise what "boot-volume" names today (this system, as a
 * rule; then it goes through the internal iSCPreboot partition, see
 * macos.cpp): a write is allowed only when boot-volume names an
 * internal partition and a volume group found on the disks, which
 * proves the GUIDs are printed the way iBoot wrote them on this machine.
 */

constexpr u32 macosMaxTargets = 6;

struct macosTarget {
	char name[64];  /* the System volume's name */
	char value[112]; /* the alt-boot-volume value */
	bool internal;
};

/* Reads the disks and the NVRAM once; later calls return at once. */
void macosScan(const struct bootArgs *ba);

/* The internal installs, the ones the menu lists. */
u32 macosCount(void);
const struct macosTarget *macosGet(u32 i);

/* Why no install is listed, or null. */
const char *macosNote(void);

/*
 * Makes iBoot start install `i` on the next boot (alt-boot-volume),
 * reading the flash back to check. Null when done, else why not (the
 * NVRAM is untouched or left valid). The caller then restarts.
 */
const char *macosBootNext(u32 i);
