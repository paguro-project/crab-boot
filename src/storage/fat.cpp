// SPDX-License-Identifier: GPL-2.0
/*
 * FAT reader, see fat.h. Section numbers are from the Microsoft FAT
 * specification 1.03 ("FAT: General Overview of On-Disk Format"); every
 * field is little-endian and read byte by byte (no unaligned loads).
 */

#include "fat.h"
#include "string.h"

/* One device block of cache: directory walks and FAT lookups touch the
 * same block many times in a row. */
alignas(64) static u8 cacheBuf[4096];
static u64 cacheLba = ~0ull;
static void *cacheCtx;

static u16 le16(const u8 *p)
{
	return (u16)(p[0] | (p[1] << 8));
}

static u32 le32(const u8 *p)
{
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((u32)p[3] << 24);
}

/* Copies `len` bytes at byte offset `off` of the partition. */
static bool readBytes(const struct fatVolume &v, u64 off, void *dst,
		      u32 len)
{
	u8 *out = static_cast<u8 *>(dst);
	if (off + len > v.bytes)
		return false;
	while (len) {
		u64 lba = v.first + off / v.blockSize;
		u32 in = (u32)(off % v.blockSize);
		if (lba != cacheLba || v.ctx != cacheCtx) {
			cacheLba = ~0ull;
			if (!v.read(v.ctx, lba, 1, cacheBuf))
				return false;
			cacheLba = lba;
			cacheCtx = v.ctx;
		}
		u32 n = v.blockSize - in;
		if (n > len)
			n = len;
		memcpy(out, cacheBuf + in, n);
		out += n;
		off += n;
		len -= n;
	}
	return true;
}

FatStatus fatMount(struct fatVolume &v, fatReadFn read, void *ctx,
		   u32 blockSize, u64 firstBlock, u64 blocks)
{
	memset(&v, 0, sizeof(v));
	if (blockSize < 512 || blockSize > sizeof(cacheBuf))
		return FatStatus::ioError;
	v.read = read;
	v.ctx = ctx;
	v.blockSize = blockSize;
	v.first = firstBlock;
	v.bytes = blocks * blockSize;
	cacheLba = ~0ull; /* a new drive may answer at the same block */

	u8 bs[96];
	u8 sig[2];
	if (!readBytes(v, 0, bs, sizeof(bs)) || !readBytes(v, 510, sig, 2))
		return FatStatus::ioError;

	/* BPB (3.1): jump instruction, then the fields checked here. */
	u32 bytsPerSec = le16(bs + 11);
	u32 secPerClus = bs[13];
	u32 rsvd = le16(bs + 14);
	u32 numFats = bs[16];
	u32 rootEnt = le16(bs + 17);
	u32 totSec = le16(bs + 19) ? le16(bs + 19) : le32(bs + 32);
	u32 fatSz = le16(bs + 22) ? le16(bs + 22) : le32(bs + 36);
	if (sig[0] != 0x55 || sig[1] != 0xaa || (bs[0] != 0xeb && bs[0] != 0xe9))
		return FatStatus::notFat;
	if ((bytsPerSec != 512 && bytsPerSec != 1024 && bytsPerSec != 2048 &&
	     bytsPerSec != 4096) ||
	    !secPerClus || (secPerClus & (secPerClus - 1)) || !rsvd ||
	    !numFats || !fatSz || !totSec)
		return FatStatus::notFat;

	/* Layout and type by cluster count (3.5). */
	u32 rootSecs = (rootEnt * 32 + bytsPerSec - 1) / bytsPerSec;
	u32 meta = rsvd + numFats * fatSz + rootSecs;
	if (meta >= totSec || (u64)totSec * bytsPerSec > v.bytes)
		return FatStatus::notFat;
	v.clusters = (totSec - meta) / secPerClus;
	v.bits = v.clusters < 4085 ? 12 : v.clusters < 65525 ? 16 : 32;
	v.clusterBytes = secPerClus * bytsPerSec;
	v.fatOff = (u64)rsvd * bytsPerSec;
	v.rootOff = v.fatOff + (u64)numFats * fatSz * bytsPerSec;
	v.rootBytes = rootSecs * bytsPerSec;
	v.dataOff = v.rootOff + v.rootBytes;
	if (v.bits == 32) {
		if (rootEnt)
			return FatStatus::notFat;
		v.rootCluster = le32(bs + 44);
		if (v.rootCluster < 2 || v.rootCluster >= v.clusters + 2)
			return FatStatus::notFat;
	} else if (!rootEnt) {
		return FatStatus::notFat;
	}
	return FatStatus::ok;
}

/* Next cluster of a chain (4), or 0 at the end, on a bad or free entry,
 * or on an I/O error. */
static u32 nextCluster(const struct fatVolume &v, u32 c)
{
	u8 b[4] = {};
	u32 n;
	if (v.bits == 32) {
		if (!readBytes(v, v.fatOff + (u64)c * 4, b, 4))
			return 0;
		n = le32(b) & 0x0fffffff;
	} else if (v.bits == 16) {
		if (!readBytes(v, v.fatOff + (u64)c * 2, b, 2))
			return 0;
		n = le16(b);
	} else {
		/* 12-bit entries share bytes: entry c starts at 1.5 * c. */
		if (!readBytes(v, v.fatOff + c + c / 2, b, 2))
			return 0;
		n = le16(b);
		n = (c & 1) ? n >> 4 : n & 0xfff;
	}
	return n >= 2 && n < v.clusters + 2 ? n : 0;
}

static u64 clusterOff(const struct fatVolume &v, u32 c)
{
	return v.dataOff + (u64)(c - 2) * v.clusterBytes;
}

bool fatNameEq(const char *a, const char *b)
{
	for (;; a++, b++) {
		char x = *a, y = *b;
		if (x >= 'A' && x <= 'Z')
			x = (char)(x + 32);
		if (y >= 'A' && y <= 'Z')
			y = (char)(y + 32);
		if (x != y)
			return false;
		if (!x)
			return true;
	}
}

/* Checksum of an 8.3 name, kept in each long-name entry (7.2). */
static u8 shortSum(const u8 *n)
{
	u8 s = 0;
	for (u32 i = 0; i < 11; i++)
		s = (u8)(((s & 1) << 7) + (s >> 1) + n[i]);
	return s;
}

/* The state of a directory walk: long-name pieces come before the 8.3
 * entry they belong to, last piece first (7). */
struct dirWalk {
	fatDirFn fn;
	void *user;
	char lfn[128];
	u8 lfnSum;
	u8 lfnNext; /* sequence number expected next, 0: none pending */
	bool lfnOk;
	bool stop;
};

static void lfnPiece(struct dirWalk &w, const u8 *e)
{
	u8 ord = e[0];
	u32 seq = ord & 0x1f;
	if (ord & 0x40) {
		memset(w.lfn, 0, sizeof(w.lfn));
		w.lfnSum = e[13];
		w.lfnOk = seq >= 1;
		w.lfnNext = (u8)seq;
	}
	if (!w.lfnOk || seq != w.lfnNext || e[13] != w.lfnSum) {
		w.lfnOk = false;
		return;
	}
	/* 13 UCS-2 characters at offsets 1, 14 and 28 (7, table 2). */
	static const u8 at[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24,
				   28, 30 };
	u32 pos = (seq - 1) * 13;
	for (u32 i = 0; i < 13; i++, pos++) {
		u16 c = le16(e + at[i]);
		if (c == 0 || c == 0xffff)
			break;
		if (pos < sizeof(w.lfn) - 1)
			w.lfn[pos] = c < 0x80 ? (char)c : '?';
	}
	w.lfnNext = (u8)(seq - 1);
}

/* One 32-byte entry (6). Returns false at the end of the directory. */
static bool dirEntry(struct dirWalk &w, const u8 *e)
{
	if (e[0] == 0x00)
		return false;
	if (e[0] == 0xe5) {
		w.lfnOk = false;
		return true;
	}
	u8 attr = e[11];
	if ((attr & 0x3f) == 0x0f) {
		lfnPiece(w, e);
		return true;
	}
	bool longOk = w.lfnOk && w.lfnNext == 0 && w.lfnSum == shortSum(e);
	w.lfnOk = false;
	if (attr & 0x08) /* volume label */
		return true;
	if (e[0] == '.' && (e[1] == ' ' || (e[1] == '.' && e[2] == ' ')))
		return true;

	struct fatEntry f;
	memset(&f, 0, sizeof(f));
	if (longOk) {
		memcpy(f.name, w.lfn, sizeof(f.name));
		f.name[sizeof(f.name) - 1] = 0;
	} else {
		/* 8.3, with the NT lower-case flags (byte 12, bits 3 and 4). */
		u32 n = 0;
		for (u32 i = 0; i < 8 && e[i] != ' '; i++) {
			char c = (char)(i == 0 && e[0] == 0x05 ? 0xe5 : e[i]);
			if ((e[12] & 0x08) && c >= 'A' && c <= 'Z')
				c = (char)(c + 32);
			f.name[n++] = (u8)c < 0x80 ? c : '?';
		}
		if (e[8] != ' ') {
			f.name[n++] = '.';
			for (u32 i = 8; i < 11 && e[i] != ' '; i++) {
				char c = (char)e[i];
				if ((e[12] & 0x10) && c >= 'A' && c <= 'Z')
					c = (char)(c + 32);
				f.name[n++] = (u8)c < 0x80 ? c : '?';
			}
		}
	}
	f.cluster = le16(e + 26) | ((u32)le16(e + 20) << 16);
	f.size = le32(e + 28);
	f.dir = attr & 0x10;
	if (!w.fn(w.user, f))
		w.stop = true;
	return !w.stop;
}

bool fatList(const struct fatVolume &v, const struct fatEntry *dir,
	     fatDirFn fn, void *user)
{
	struct dirWalk w;
	memset(&w, 0, sizeof(w));
	w.fn = fn;
	w.user = user;
	u8 e[32];

	u32 c = dir ? dir->cluster : 0;
	if (!c && v.bits != 32) {
		/* FAT12/16 root: a fixed region before the data area. */
		for (u32 o = 0; o < v.rootBytes; o += 32) {
			if (!readBytes(v, v.rootOff + o, e, 32))
				return false;
			if (!dirEntry(w, e))
				return true;
		}
		return true;
	}
	if (!c)
		c = v.rootCluster;
	/* Bounded by the cluster count, so a looped chain ends. */
	for (u32 hops = 0; c && hops < v.clusters; hops++) {
		u64 base = clusterOff(v, c);
		for (u32 o = 0; o < v.clusterBytes; o += 32) {
			if (!readBytes(v, base + o, e, 32))
				return false;
			if (!dirEntry(w, e))
				return true;
		}
		c = nextCluster(v, c);
	}
	return true;
}

struct findCtx {
	const char *name;
	u32 len;
	struct fatEntry *out;
	bool found;
};

static bool findOne(void *user, const struct fatEntry &e)
{
	struct findCtx &f = *static_cast<struct findCtx *>(user);
	char want[128];
	if (f.len >= sizeof(want))
		return true;
	memcpy(want, f.name, f.len);
	want[f.len] = 0;
	if (!fatNameEq(e.name, want))
		return true;
	*f.out = e;
	f.found = true;
	return false;
}

bool fatLookup(const struct fatVolume &v, const char *path,
	       struct fatEntry &out)
{
	struct fatEntry cur;
	memset(&cur, 0, sizeof(cur));
	cur.dir = true; /* the root */
	const char *p = path;
	while (*p) {
		while (*p == '/')
			p++;
		if (!*p)
			break;
		const char *end = p;
		while (*end && *end != '/')
			end++;
		if (!cur.dir)
			return false;
		struct fatEntry next;
		struct findCtx f = { p, (u32)(end - p), &next, false };
		if (!fatList(v, &cur, findOne, &f) || !f.found)
			return false;
		cur = next;
		p = end;
	}
	out = cur;
	return true;
}

u32 fatRead(const struct fatVolume &v, const struct fatEntry &f, u32 off,
	    u8 *buf, u32 len)
{
	if (f.dir || off >= f.size || !f.cluster)
		return 0;
	if (len > f.size - off)
		len = f.size - off;
	u32 c = f.cluster;
	u32 skip = off / v.clusterBytes;
	for (u32 i = 0; i < skip && c; i++)
		c = nextCluster(v, c);
	u32 done = 0, in = off % v.clusterBytes;
	while (c && done < len) {
		u32 n = v.clusterBytes - in;
		if (n > len - done)
			n = len - done;
		if (!readBytes(v, clusterOff(v, c) + in, buf + done, n))
			break;
		done += n;
		in = 0;
		c = nextCluster(v, c);
	}
	return done;
}

/* One run of the file: `bytes` at partition offset `off` into dst. */
static bool readRun(const struct fatVolume &v, u64 off, u8 *dst, u32 bytes)
{
	u32 bs = v.blockSize;
	if (off % bs) /* not block-aligned: byte reads through the cache */
		return readBytes(v, off, dst, bytes);
	u32 whole = bytes / bs;
	if (whole) {
		if (off + (u64)whole * bs > v.bytes ||
		    !v.read(v.ctx, v.first + off / bs, whole, dst))
			return false;
		/* The cache may hold a block this read went past. */
		cacheLba = ~0ull;
	}
	u32 tail = bytes % bs;
	return !tail || readBytes(v, off + (u64)whole * bs,
				  dst + (u64)whole * bs, tail);
}

bool fatReadAll(const struct fatVolume &v, const struct fatEntry &f,
		u8 *dst, fatProgressFn progress, void *user)
{
	if (f.dir)
		return false;
	u32 left = f.size, done = 0;
	u32 c = f.cluster;
	/* A run is at most 4 MiB, so progress is reported along the way. */
	const u32 runMax = (4u << 20) / v.clusterBytes ? (4u << 20) / v.clusterBytes : 1;
	for (u32 hops = 0; left && c && hops < v.clusters;) {
		u32 first = c, n = 1;
		u32 next = nextCluster(v, c);
		hops++;
		while (next == c + 1 && (u64)n * v.clusterBytes < left &&
		       n < runMax) {
			c = next;
			n++;
			next = nextCluster(v, c);
			hops++;
		}
		u64 runBytes = (u64)n * v.clusterBytes;
		u32 bytes = runBytes < left ? (u32)runBytes : left;
		if (!readRun(v, clusterOff(v, first), dst + done, bytes))
			return false;
		done += bytes;
		left -= bytes;
		if (progress)
			progress(user, done, f.size);
		c = next;
	}
	return left == 0;
}

const char *fatStatusName(FatStatus s)
{
	switch (s) {
	case FatStatus::ok:
		return "ok";
	case FatStatus::ioError:
		return "read error";
	case FatStatus::notFat:
		return "not FAT";
	}
	return "?";
}
