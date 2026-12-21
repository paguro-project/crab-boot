// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "fat.h"
#include "types.h"

/*
 * Boot Loader Specification, type #1 entries (uapi-group.org
 * specifications/boot_loader_specification): /loader/entries/NAME.conf on
 * an EFI System or XBOOTLDR partition. When a partition has none, kernel
 * images named Image* or vmlinuz* in its root or /boot are listed
 * instead. Nothing is loaded here: the entries are only found, checked
 * (the kernel file exists) and sorted for the menu.
 */

struct blsEntry {
	char id[64];       /* .conf name without the suffix, or file name */
	char title[64];
	char version[40];
	char sortKey[32];
	char linux[96];    /* path on the partition */
	char initrd[96];   /* first initrd line, if any */
	char devicetree[96];
	char options[160];
	u32 part;          /* GPT entry number of the partition */
	u32 kernelBytes;   /* size of the linux file, 0 if missing */
	bool fallback;     /* found by file name, no .conf */
	bool missing;      /* the linux file is not on the partition */
};

/* What a partition scan saw, for the menu's notice. */
struct blsPartInfo {
	u32 entries;  /* .conf files read */
	u32 skipped;  /* entries for another architecture or EFI programs */
	u32 found;    /* blsEntry records added */
	bool hasDir;  /* /loader/entries exists */
};

/*
 * Appends the entries of one FAT partition to out[*count..max). Returns
 * false on an I/O error.
 */
bool blsScan(const struct fatVolume &v, u32 part, struct blsEntry *out,
	     u32 max, u32 *count, struct blsPartInfo &info);

/* Entries whose kernel exists first, entry files before kernels found by
 * name; then the systemd-boot order: with a sort-key first (by sort-key,
 * then version, newest first), the rest by id, newest version first. */
void blsSort(struct blsEntry *e, u32 n);

/* Version comparison of the BLS ("strverscmp"-like): runs of digits
 * compare as numbers. */
int blsVersionCmp(const char *a, const char *b);
