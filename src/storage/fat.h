// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/*
 * FAT12/16/32 reader (Microsoft "FAT: General Overview of On-Disk
 * Format" 1.03, with VFAT long names). Read-only: no field is ever
 * written back, nothing is repaired. Enough for an EFI System Partition
 * or an XBOOTLDR partition: walk directories, find a path, read a file.
 */

/* Reads `count` device blocks from `lba` into `buf`; false on I/O error. */
using fatReadFn = bool (*)(void *ctx, u64 lba, u32 count, u8 *buf);

enum class FatStatus : u8 {
	ok,
	ioError,
	notFat, /* no valid boot sector / BPB */
};

struct fatVolume {
	fatReadFn read;
	void *ctx;
	u32 blockSize; /* device block, 512 or 4096 */
	u64 first;     /* first device block of the partition */
	u64 bytes;     /* partition size */
	u8 bits;       /* 12, 16 or 32 */
	u32 clusterBytes;
	u32 clusters;    /* data clusters: valid numbers are 2..clusters+1 */
	u64 fatOff;      /* byte offset of the first FAT */
	u64 rootOff;     /* FAT12/16: byte offset of the fixed root */
	u32 rootBytes;   /* FAT12/16: its size */
	u32 rootCluster; /* FAT32: first cluster of the root */
	u64 dataOff;     /* byte offset of cluster 2 */
};

struct fatEntry {
	char name[128]; /* long name if present, else 8.3; non-ASCII as '?' */
	u32 cluster;    /* 0: the root directory */
	u32 size;
	bool dir;
};

FatStatus fatMount(struct fatVolume &v, fatReadFn read, void *ctx,
		   u32 blockSize, u64 firstBlock, u64 blocks);

/* Called per directory entry ("." and ".." skipped); return false to
 * stop the walk. */
using fatDirFn = bool (*)(void *user, const struct fatEntry &e);

/* Walks directory `dir` (null: the root). False on I/O error. */
bool fatList(const struct fatVolume &v, const struct fatEntry *dir,
	     fatDirFn fn, void *user);

/* Finds `path` ("/loader/entries", case-insensitive like FAT itself). */
bool fatLookup(const struct fatVolume &v, const char *path,
	       struct fatEntry &out);

/* Reads up to `len` bytes of file `f` from offset `off`; returns the
 * bytes read (0 at the end or on error). */
u32 fatRead(const struct fatVolume &v, const struct fatEntry &f, u32 off,
	    u8 *buf, u32 len);

/* Progress of fatReadAll: bytes done so far, of the file size. */
using fatProgressFn = void (*)(void *user, u32 done, u32 total);

/*
 * Reads all of file `f` into `dst` (f.size bytes). Runs of consecutive
 * clusters are read as large device reads straight into `dst` (the
 * caller's memory must be a valid DMA target); unaligned pieces go
 * through the block cache. False on an I/O error or a short chain.
 */
bool fatReadAll(const struct fatVolume &v, const struct fatEntry &f,
		u8 *dst, fatProgressFn progress, void *user);

const char *fatStatusName(FatStatus s);

/* ASCII case-insensitive compare, as FAT names match. */
bool fatNameEq(const char *a, const char *b);
