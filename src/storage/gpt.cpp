// SPDX-License-Identifier: GPL-2.0
/*
 * GPT reader, see gpt.h. Field offsets are from UEFI 2.10 tables 5.5
 * (header) and 5.6 (partition entry); every field is little-endian.
 */

#include "gpt.h"

#include "crc32.h"
#include "string.h"

constexpr u64 gptSignature = 0x5452415020494645ull; /* "EFI PART" */
constexpr u32 maxEntryBytes = 128 * 128; /* the usual array: 16 KiB */

/* Scratch for one block (up to 4 KiB) and for the entry array. */
alignas(64) static u8 hdrBuf[4096];
alignas(64) static u8 entryBuf[maxEntryBytes + 4096];

static u16 le16(const u8 *p)
{
	return (u16)(p[0] | (p[1] << 8));
}

static u32 le32(const u8 *p)
{
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((u32)p[3] << 24);
}

static u64 le64(const u8 *p)
{
	return le32(p) | ((u64)le32(p + 4) << 32);
}

/* CRC-32 as UEFI uses it (crc32.h). */
static u32 crc32(const u8 *p, u32 len)
{
	return crc32Ieee(p, len);
}

/* GUIDs in their on-disk byte order: the first three fields are
 * little-endian (UEFI appendix A). */
struct typeGuid {
	GptType type;
	u8 g[16];
};
static const struct typeGuid typeGuids[] = {
	{ GptType::efiSystem, { 0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11,
				0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b } },
	{ GptType::xbootldr, { 0xff, 0xc2, 0x13, 0xbc, 0xe6, 0x59, 0x62, 0x42,
			       0xa3, 0x52, 0xb2, 0x75, 0xfd, 0x6f, 0x71, 0x72 } },
	{ GptType::basicData, { 0xa2, 0xa0, 0xd0, 0xeb, 0xe5, 0xb9, 0x33, 0x44,
				0x87, 0xc0, 0x68, 0xb6, 0xb7, 0x26, 0x99, 0xc7 } },
	{ GptType::linuxData, { 0xaf, 0x3d, 0xc6, 0x0f, 0x83, 0x84, 0x72, 0x47,
				0x8e, 0x79, 0x3d, 0x69, 0xd8, 0x47, 0x7d, 0xe4 } },
	{ GptType::linuxSwap, { 0x6d, 0xfd, 0x57, 0x06, 0xab, 0xa4, 0xc4, 0x43,
				0x84, 0xe5, 0x09, 0x33, 0xc8, 0x4b, 0x4f, 0x4f } },
	{ GptType::apfs, { 0xef, 0x57, 0x34, 0x7c, 0x00, 0x00, 0xaa, 0x11,
			   0xaa, 0x11, 0x00, 0x30, 0x65, 0x43, 0xec, 0xac } },
	{ GptType::appleHfs, { 0x00, 0x53, 0x46, 0x48, 0x00, 0x00, 0xaa, 0x11,
			       0xaa, 0x11, 0x00, 0x30, 0x65, 0x43, 0xec, 0xac } },
	{ GptType::appleBoot, { 0x74, 0x6f, 0x6f, 0x42, 0x00, 0x00, 0xaa, 0x11,
				0xaa, 0x11, 0x00, 0x30, 0x65, 0x43, 0xec, 0xac } },
	{ GptType::appleIsc, { 0x61, 0x69, 0x64, 0x69, 0x00, 0x67, 0xaa, 0x11,
			       0xaa, 0x11, 0x00, 0x30, 0x65, 0x43, 0xec, 0xac } },
	{ GptType::appleRecovery, { 0x72, 0x76, 0x63, 0x52, 0x00, 0x79, 0xaa,
				    0x11, 0xaa, 0x11, 0x00, 0x30, 0x65, 0x43,
				    0xec, 0xac } },
};

static GptType classify(const u8 *g)
{
	for (const struct typeGuid &t : typeGuids) {
		u32 i = 0;
		while (i < 16 && t.g[i] == g[i])
			i++;
		if (i == 16)
			return t.type;
	}
	return GptType::unknown;
}

static bool isZero(const u8 *p, u32 len)
{
	for (u32 i = 0; i < len; i++)
		if (p[i])
			return false;
	return true;
}

/*
 * Reads and checks the header at `lba` (UEFI 5.3.2: signature, header
 * CRC over HeaderSize bytes with its own field zeroed, MyLBA, entry
 * array CRC), then lists the used entries into `out`.
 */
static GptStatus readAt(gptReadFn read, void *ctx, u32 bs, u64 blocks,
			u64 lba, struct gptTable &out)
{
	if (!read(ctx, lba, 1, hdrBuf))
		return GptStatus::ioError;
	if (le64(hdrBuf) != gptSignature)
		return GptStatus::noGpt;

	u32 hdrSize = le32(hdrBuf + 12);
	u32 hdrCrc = le32(hdrBuf + 16);
	if (hdrSize < 92 || hdrSize > bs)
		return GptStatus::badCrc;
	for (u32 i = 16; i < 20; i++)
		hdrBuf[i] = 0;
	if (crc32(hdrBuf, hdrSize) != hdrCrc || le64(hdrBuf + 24) != lba)
		return GptStatus::badCrc;

	u64 entryLba = le64(hdrBuf + 72);
	u32 nEntries = le32(hdrBuf + 80);
	u32 entrySize = le32(hdrBuf + 84);
	u32 arrayCrc = le32(hdrBuf + 88);
	if (entrySize < 128 || (entrySize & 7) || !nEntries ||
	    (u64)nEntries * entrySize > maxEntryBytes || entryLba >= blocks)
		return GptStatus::badCrc;

	u32 bytes = nEntries * entrySize;
	u32 nBlocks = (bytes + bs - 1) / bs;
	if (entryLba + nBlocks > blocks || nBlocks * bs > sizeof(entryBuf))
		return GptStatus::badCrc;
	if (!read(ctx, entryLba, nBlocks, entryBuf))
		return GptStatus::ioError;
	if (crc32(entryBuf, bytes) != arrayCrc)
		return GptStatus::badCrc;

	out.count = 0;
	for (u32 i = 0; i < nEntries && out.count < gptMaxParts; i++) {
		const u8 *e = entryBuf + i * entrySize;
		if (isZero(e, 16)) /* unused entry */
			continue;
		struct gptPart &p = out.parts[out.count++];
		p.index = i + 1;
		p.type = classify(e);
		p.firstLba = le64(e + 32);
		p.lastLba = le64(e + 40);
		memcpy(p.guid, e + 16, sizeof(p.guid));
		u32 k = 0;
		for (; k < 36; k++) {
			u16 c = le16(e + 56 + 2 * k);
			if (!c)
				break;
			p.name[k] = c >= 0x20 && c < 0x7f ? (char)c : '?';
		}
		p.name[k] = '\0';
	}
	return GptStatus::ok;
}

GptStatus gptRead(gptReadFn read, void *ctx, u32 blockSize, u64 blocks,
		  struct gptTable &out)
{
	out.count = 0;
	out.backup = false;
	if (blockSize < 512 || blockSize > sizeof(hdrBuf) || blocks < 3)
		return GptStatus::noGpt;

	/* Protective MBR (UEFI 5.2.3): boot signature and a 0xEE entry.
	 * Hybrid MBRs list it among others, so any slot counts. */
	if (!read(ctx, 0, 1, hdrBuf))
		return GptStatus::ioError;
	bool protective = false;
	if (hdrBuf[510] == 0x55 && hdrBuf[511] == 0xaa)
		for (u32 i = 0; i < 4; i++)
			if (hdrBuf[446 + 16 * i + 4] == 0xee)
				protective = true;
	if (!protective)
		return GptStatus::noGpt;

	GptStatus st = readAt(read, ctx, blockSize, blocks, 1, out);
	if (st == GptStatus::ok || st == GptStatus::ioError)
		return st;
	GptStatus bk = readAt(read, ctx, blockSize, blocks, blocks - 1, out);
	if (bk == GptStatus::ok) {
		out.backup = true;
		return bk;
	}
	return st == GptStatus::noGpt && bk == GptStatus::noGpt
		? GptStatus::noGpt : GptStatus::badCrc;
}

const char *gptTypeName(GptType t)
{
	switch (t) {
	case GptType::efiSystem: return "EFI system";
	case GptType::xbootldr: return "Linux extended boot";
	case GptType::basicData: return "Basic data";
	case GptType::linuxData: return "Linux filesystem";
	case GptType::linuxSwap: return "Linux swap";
	case GptType::apfs: return "APFS";
	case GptType::appleHfs: return "HFS+";
	case GptType::appleBoot: return "Apple boot";
	case GptType::appleIsc: return "iBoot system container";
	case GptType::appleRecovery: return "Apple recovery";
	default: return "unknown";
	}
}

const char *gptStatusName(GptStatus s)
{
	switch (s) {
	case GptStatus::ok: return "ok";
	case GptStatus::ioError: return "read error";
	case GptStatus::noGpt: return "no GPT";
	case GptStatus::badCrc: return "GPT damaged (CRC)";
	}
	return "?";
}
