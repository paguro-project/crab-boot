// SPDX-License-Identifier: GPL-2.0
/*
 * APFS volume groups (apfs.h). Offsets, Apple File System Reference:
 *
 *   obj_phys_t        o_cksum 0 (u64), o_oid 8, o_xid 16, o_type 24
 *   nx_superblock_t   nx_magic 32 ("NXSB"), nx_block_size 36,
 *                     nx_xp_desc_blocks 104 (bit 31: not contiguous),
 *                     nx_xp_desc_base 112, nx_omap_oid 160,
 *                     nx_max_file_systems 180, nx_fs_oid[100] 184
 *   omap_phys_t       om_tree_oid 48
 *   btree_node_phys_t btn_flags 32 (ROOT 1, LEAF 2, FIXED_KV_SIZE 4),
 *                     btn_level 34, btn_nkeys 36, btn_table_space 40
 *                     (nloc: off, len), btn_data 56; a root node ends
 *                     with a 40-byte btree_info_t
 *   omap_key_t        ok_oid 0, ok_xid 8; omap_val_t ov_paddr 8; in a
 *                     non-leaf node the value is the child's address
 *   apfs_superblock_t apfs_magic 32 ("APSB"), apfs_vol_uuid 240,
 *                     apfs_volname 704 (256 bytes), apfs_role 964,
 *                     apfs_volume_group_id 1008
 *
 * The same offsets as asahi-bless/src/lib.rs (NxSuperblock, OmapPhys,
 * BTreeNodePhys, ApfsSuperblock).
 */
#include "apfs.h"

#include "string.h"

namespace {

constexpr u32 blockSize = 4096; /* the only size this reader takes */
constexpr u32 magicNx = 0x4253584e; /* "NXSB" */
constexpr u32 magicVol = 0x42535041; /* "APSB" */
constexpr u32 maxFileSystems = 100;
constexpr u16 roleSystem = 0x0001;
constexpr u16 btRoot = 0x1;
constexpr u16 btFixed = 0x4;
constexpr u32 nodeHeader = 56;
constexpr u32 btreeInfo = 40;
constexpr u32 maxDepth = 4;

alignas(64) u8 gSb[blockSize];   /* the container superblock in use */
alignas(64) u8 gBlk[blockSize];  /* any other object */

u16 le16(const u8 *p)
{
	return (u16)(p[0] | p[1] << 8);
}

u32 le32(const u8 *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24;
}

u64 le64(const u8 *p)
{
	return le32(p) | (u64)le32(p + 4) << 32;
}

/* Fletcher-64 over the object after its checksum field (Apple File
 * System Reference, "Object checksums"). */
bool checksumOk(const u8 *b)
{
	const u64 mod = 0xffffffffull;
	u64 s1 = 0, s2 = 0;
	for (u32 i = 8; i < blockSize; i += 4) {
		s1 = (s1 + le32(b + i)) % mod;
		s2 = (s2 + s1) % mod;
	}
	u64 lo = mod - ((s1 + s2) % mod);
	u64 hi = mod - ((s1 + lo) % mod);
	return (hi << 32 | lo) == le64(b);
}

bool readBlock(const struct apfsSource &src, u64 block, u8 *buf)
{
	u32 per = blockSize / src.devBlockSize;
	if (block >= src.lbaCount / per)
		return false;
	return src.read(src.ctx, src.firstLba + block * per, per, buf);
}

/* Reads object `block` and checks its checksum. */
ApfsStatus readObject(const struct apfsSource &src, u64 block, u8 *buf)
{
	if (!readBlock(src, block, buf))
		return ApfsStatus::ioError;
	return checksumOk(buf) ? ApfsStatus::ok : ApfsStatus::badChecksum;
}

/*
 * Physical address of virtual object `oid` at transaction `xid` or
 * before, in the object map whose tree root is `root`: the newest
 * version not newer than `xid`. 0 when absent.
 */
u64 omapLookup(const struct apfsSource &src, u64 root, u64 oid, u64 xid,
	       ApfsStatus *st)
{
	u64 node = root;
	for (u32 depth = 0; depth < maxDepth; depth++) {
		*st = readObject(src, node, gBlk);
		if (*st != ApfsStatus::ok)
			return 0;
		u16 flags = le16(gBlk + 32);
		u16 level = le16(gBlk + 34);
		u32 nkeys = le32(gBlk + 36);
		u16 tocOff = le16(gBlk + 40), tocLen = le16(gBlk + 42);
		if (!(flags & btFixed)) {
			*st = ApfsStatus::unsupported;
			return 0;
		}
		u32 toc = nodeHeader + tocOff;
		u32 keys = toc + tocLen;
		u32 valEnd = blockSize - ((flags & btRoot) ? btreeInfo : 0);
		if (keys > blockSize || nkeys * 4 > tocLen) {
			*st = ApfsStatus::unsupported;
			return 0;
		}

		u64 best = 0, bestXid = 0;
		bool found = false;
		for (u32 i = 0; i < nkeys; i++) {
			u16 k = le16(gBlk + toc + 4 * i);
			u16 v = le16(gBlk + toc + 4 * i + 2);
			if (keys + k + 16 > blockSize || v > valEnd ||
			    valEnd - v + 16 > blockSize) {
				*st = ApfsStatus::unsupported;
				return 0;
			}
			u64 kOid = le64(gBlk + keys + k);
			u64 kXid = le64(gBlk + keys + k + 8);
			const u8 *val = gBlk + valEnd - v;
			if (level) {
				/* Keys are sorted: the last one not above
				 * (oid, xid) leads to it. */
				if (kOid < oid || (kOid == oid && kXid <= xid)) {
					best = le64(val);
					found = true;
				}
			} else if (kOid == oid && kXid <= xid &&
				   (!found || kXid >= bestXid)) {
				best = le64(val + 8); /* ov_paddr */
				bestXid = kXid;
				found = true;
			}
		}
		if (!found)
			return 0;
		if (!level)
			return best;
		node = best;
	}
	*st = ApfsStatus::unsupported;
	return 0;
}

/* Copies a NUL-terminated UTF-8 name, cut on a character boundary. */
void copyName(char *dst, u32 size, const u8 *src, u32 max)
{
	u32 n = 0;
	while (n < max && src[n])
		n++;
	if (n > size - 1) {
		n = size - 1;
		while (n && (src[n] & 0xc0) == 0x80)
			n--;
	}
	memcpy(dst, src, n);
	dst[n] = 0;
}

bool isNil(const u8 *u)
{
	for (u32 i = 0; i < 16; i++)
		if (u[i])
			return false;
	return true;
}

} // namespace

const char *apfsStatusName(ApfsStatus s)
{
	switch (s) {
	case ApfsStatus::ok: return "ok";
	case ApfsStatus::ioError: return "read error";
	case ApfsStatus::notApfs: return "not APFS";
	case ApfsStatus::badChecksum: return "bad checksum";
	case ApfsStatus::unsupported: return "unsupported layout";
	}
	return "?";
}

ApfsStatus apfsScan(const struct apfsSource &src, struct apfsGroup *out,
		    u32 max, u32 *count)
{
	*count = 0;
	if (!src.devBlockSize || blockSize % src.devBlockSize)
		return ApfsStatus::unsupported;

	/* Block 0 holds a copy of the superblock; the checkpoint area holds
	 * the newer ones. */
	ApfsStatus st = readObject(src, 0, gSb);
	if (st == ApfsStatus::ioError)
		return st;
	if (le32(gSb + 32) != magicNx)
		return ApfsStatus::notApfs;
	if (st != ApfsStatus::ok)
		return st;
	if (le32(gSb + 36) != blockSize)
		return ApfsStatus::unsupported;

	u32 descBlocks = le32(gSb + 104);
	u64 descBase = le64(gSb + 112);
	if (!(descBlocks & bit(31))) {
		u64 xid = le64(gSb + 16);
		for (u32 i = 0; i < descBlocks; i++) {
			if (readObject(src, descBase + i, gBlk) != ApfsStatus::ok ||
			    le32(gBlk + 32) != magicNx || le64(gBlk + 16) <= xid)
				continue;
			xid = le64(gBlk + 16);
			memcpy(gSb, gBlk, blockSize);
		}
	}
	u64 xid = le64(gSb + 16);

	st = readObject(src, le64(gSb + 160), gBlk);
	if (st != ApfsStatus::ok)
		return st;
	u64 root = le64(gBlk + 48);

	u32 nfs = le32(gSb + 180);
	if (!nfs || nfs > maxFileSystems)
		nfs = maxFileSystems;
	for (u32 i = 0; i < nfs; i++) {
		u64 oid = le64(gSb + 184 + 8 * i);
		if (!oid)
			continue;
		u64 pa = omapLookup(src, root, oid, xid, &st);
		if (!pa) {
			if (st != ApfsStatus::ok)
				return st;
			continue;
		}
		st = readObject(src, pa, gBlk);
		if (st != ApfsStatus::ok)
			return st;
		if (le32(gBlk + 32) != magicVol)
			continue;
		const u8 *vg = gBlk + 1008;
		if (isNil(vg))
			continue; /* Preboot, Recovery, VM: in no group */
		u16 role = le16(gBlk + 964);

		struct apfsGroup *g = nullptr;
		for (u32 k = 0; k < *count; k++)
			if (!memcmp(out[k].uuid, vg, 16))
				g = &out[k];
		if (!g) {
			if (*count >= max)
				continue;
			g = &out[(*count)++];
			memset(g, 0, sizeof(*g));
			memcpy(g->uuid, vg, 16);
		}
		g->volumes++;
		if (role == roleSystem || !g->name[0]) {
			copyName(g->name, sizeof(g->name), gBlk + 704, 256);
			if (role == roleSystem)
				g->hasSystem = true;
		}
	}
	return ApfsStatus::ok;
}
