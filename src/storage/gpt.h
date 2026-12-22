// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/*
 * GUID Partition Table reader (UEFI 2.10, chapter 5.3). Read-only: the
 * table is checked (signature, header and entry-array CRC32) and listed,
 * never repaired. The primary header at LBA 1 is used when valid, else
 * the backup at the last LBA.
 */

constexpr u32 gptMaxParts = 16;

/* Partition types crab-boot tells apart (UEFI 5.3.3, the Boot Loader
 * Specification, and the GUIDs macOS and Linux tools write). */
enum class GptType : u8 {
	unknown,
	efiSystem,   /* C12A7328-F81F-11D2-BA4B-00A0C93EC93B */
	xbootldr,    /* BC13C2FF-59E6-4262-A352-B275FD6F7172 (BLS $BOOT) */
	basicData,   /* EBD0A0A2-B9E5-4433-87C0-68B6B72699C7 (FAT, exFAT) */
	linuxData,   /* 0FC63DAF-8483-4772-8E79-3D69D8477DE4 */
	linuxSwap,   /* 0657FD6D-A4AB-43C4-84E5-0933C84B4F4F */
	apfs,        /* 7C3457EF-0000-11AA-AA11-00306543ECAC */
	appleHfs,    /* 48465300-0000-11AA-AA11-00306543ECAC */
	appleBoot,   /* 426F6F74-0000-11AA-AA11-00306543ECAC */
	appleIsc,    /* 69646961-6700-11AA-AA11-00306543ECAC (iSCPreboot) */
	appleRecovery, /* 52637672-7900-11AA-AA11-00306543ECAC */
};

struct gptPart {
	u32 index; /* 1-based entry number, as partition tools show it */
	GptType type;
	u64 firstLba, lastLba;
	u8 guid[16];   /* unique partition GUID, on-disk byte order */
	char name[37]; /* UTF-16 name, non-ASCII as '?' */
};

struct gptTable {
	u32 count;
	bool backup; /* the primary header was bad: read from the backup */
	struct gptPart parts[gptMaxParts];
};

enum class GptStatus : u8 {
	ok,
	ioError,
	noGpt,  /* no protective MBR or no valid header */
	badCrc, /* header found, but no copy passes its CRCs */
};

/* Reads `count` blocks from `lba` into `buf`; false on I/O error. */
using gptReadFn = bool (*)(void *ctx, u64 lba, u32 count, u8 *buf);

GptStatus gptRead(gptReadFn read, void *ctx, u32 blockSize, u64 blocks,
		  struct gptTable &out);
const char *gptTypeName(GptType t);
const char *gptStatusName(GptStatus s);
