// SPDX-License-Identifier: GPL-2.0
/*
 * NVRAM v3 (nvram.h). Layout and parsing rules: asahi-nvram
 * apple-nvram/src/v3.rs (StoreHeader, VarHeader, Partition::parse,
 * Nvram::apply), which follows XNU iokit/Kernel/IONVRAMV3Handler.cpp.
 * All fields are little-endian.
 */
#include "nvram.h"

#include "crc32.h"
#include "string.h"

namespace {

constexpr u8 storeSignature[4] = { '3', 'V', 'V', 'N' };
constexpr u8 storeVersion = 1;
constexpr u32 storeHeaderSize = 24;
constexpr u32 varHeaderSize = 36;
constexpr u16 varStart = 0x55aa;

constexpr u8 varAdded = 0x7f;
constexpr u8 varInDeletedTransition = 0xfe;
constexpr u8 varDeleted = 0xfd;

/* apple-nvram/src/v3.rs APPLE_COMMON_VARIABLE_GUID and
 * APPLE_SYSTEM_VARIABLE_GUID, as stored. */
constexpr u8 commonGuid[16] = { 0x7c, 0x43, 0x61, 0x10, 0xab, 0x2a,
				0x4b, 0xbb, 0xa8, 0x80, 0xfe, 0x41,
				0x99, 0x5c, 0x9f, 0x82 };
constexpr u8 systemGuid[16] = { 0x40, 0xa0, 0xdd, 0xd2, 0x77, 0xf8,
				0x43, 0x92, 0xb4, 0xa3, 0x1e, 0x73,
				0x04, 0x20, 0x65, 0x16 };

u16 le16(const u8 *p)
{
	return (u16)(p[0] | p[1] << 8);
}

u32 le32(const u8 *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24;
}

void put16(u8 *p, u16 v)
{
	p[0] = (u8)v;
	p[1] = (u8)(v >> 8);
}

void put32(u8 *p, u32 v)
{
	for (u32 i = 0; i < 4; i++)
		p[i] = (u8)(v >> (8 * i));
}

bool allFf(const u8 *p, u32 n)
{
	for (u32 i = 0; i < n; i++)
		if (p[i] != 0xff)
			return false;
	return true;
}

/* A variable header and its bounds at `off`; false when it is not one. */
bool readVar(const u8 *bank, u32 off, struct nvramVar &v)
{
	const u8 *h = bank + off;
	if (le16(h) != varStart)
		return false;
	u32 nameSize = le32(h + 8);
	u32 dataSize = le32(h + 12);
	/* Bounded by the bank, as v3.rs bounds it by the slice left. */
	if (!nameSize || nameSize > nvramBankSize ||
	    dataSize > nvramBankSize ||
	    off + varHeaderSize + nameSize + dataSize > nvramBankSize)
		return false;
	v.offset = off;
	v.size = varHeaderSize + nameSize + dataSize;
	v.state = h[2];
	v.attrs = le32(h + 4);
	v.system = !memcmp(h + 16, systemGuid, 16);
	v.name = h + varHeaderSize;
	v.nameLen = nameSize - 1;
	v.data = v.name + nameSize;
	v.dataLen = dataSize;
	return true;
}

bool isGuid(const u8 *bank, const struct nvramVar &v, const u8 *guid)
{
	return !memcmp(bank + v.offset + 16, guid, 16);
}

/* Walks the variables of a parsed bank. */
template <typename F> void walk(const struct nvramBank &b, F f)
{
	u32 off = storeHeaderSize;
	for (u32 i = 0; i < b.count; i++) {
		struct nvramVar v;
		if (!readVar(b.data, off, v))
			return;
		if (!f(v))
			return;
		off += v.size;
	}
}

bool nameIs(const struct nvramVar &v, const char *name)
{
	u32 n = (u32)strlen(name);
	return v.nameLen == n && !memcmp(v.name, name, n);
}

} // namespace

const char *nvramStatusName(NvramStatus s)
{
	switch (s) {
	case NvramStatus::ok: return "ok";
	case NvramStatus::empty: return "empty";
	case NvramStatus::notV3: return "not a v3 store";
	case NvramStatus::badHeader: return "bad store header";
	case NvramStatus::badVar: return "bad variable";
	case NvramStatus::ambiguous: return "variable present twice";
	case NvramStatus::noSpace: return "no room left";
	case NvramStatus::unsupported: return "unsupported request";
	}
	return "?";
}

bool nvramBankGeneration(const u8 *hdr, u32 *generation)
{
	if (memcmp(hdr, storeSignature, 4) || hdr[14] != storeVersion)
		return false;
	*generation = le32(hdr + 8);
	return true;
}

NvramStatus nvramParse(const u8 *bank, struct nvramBank &out)
{
	memset(&out, 0, sizeof(out));
	out.data = bank;
	if (memcmp(bank, storeSignature, 4) || bank[14] != storeVersion)
		return allFf(bank, nvramBankSize) ? NvramStatus::empty
						  : NvramStatus::notV3;
	out.size = le32(bank + 4);
	out.generation = le32(bank + 8);
	out.state = bank[12];
	out.flags = bank[13];
	out.systemSize = le32(bank + 16);
	out.commonSize = le32(bank + 20);
	if (out.size <= storeHeaderSize + varHeaderSize ||
	    out.size > nvramBankSize)
		return NvramStatus::badHeader;

	/* Partition::parse: variables until a header-sized run of 0x00/0xFF
	 * (then the erased area runs to the first byte that is not 0xFF),
	 * or until something that is not a variable header. */
	u32 off = storeHeaderSize;
	out.usableEnd = out.size;
	while (off + varHeaderSize < out.size) {
		bool blank = true;
		for (u32 i = 0; i < varHeaderSize; i++)
			if (bank[off + i] != 0 && bank[off + i] != 0xff)
				blank = false;
		if (blank) {
			u32 at = off + varHeaderSize;
			for (; at < out.size; at++)
				if (bank[at] != 0xff) {
					out.usableEnd = at;
					break;
				}
			break;
		}
		struct nvramVar v;
		if (!readVar(bank, off, v)) {
			out.usableEnd = off;
			break;
		}
		if (crc32Ieee(v.data, v.dataLen) != le32(bank + off + 32))
			return NvramStatus::badVar;
		if (v.state == varAdded) {
			if (isGuid(bank, v, systemGuid))
				out.systemUsed += v.size;
			else if (isGuid(bank, v, commonGuid))
				out.commonUsed += v.size;
		}
		out.count++;
		off += v.size;
	}
	/* The end of the last variable; when the scan stopped at something
	 * that is not a variable, usableEnd is that same place and nothing
	 * can be appended. */
	out.used = off;
	return NvramStatus::ok;
}

void nvramForEach(const struct nvramBank &b, nvramVarFn cb, void *ctx)
{
	walk(b, [&](const struct nvramVar &v) {
		return v.state != varAdded || cb(v, ctx);
	});
}

NvramStatus nvramFind(const struct nvramBank &b, const char *name, bool system,
		      struct nvramVar &out)
{
	u32 hits = 0;
	walk(b, [&](const struct nvramVar &v) {
		if (v.state == varAdded && v.system == system && nameIs(v, name)) {
			if (!hits)
				out = v;
			hits++;
		}
		return true;
	});
	if (!hits)
		return NvramStatus::empty;
	return hits == 1 ? NvramStatus::ok : NvramStatus::ambiguous;
}

NvramStatus nvramPlanSet(const struct nvramBank &b, const char *name,
			 bool system, const u8 *data, u32 len, u32 attrs,
			 struct nvramPlan &out)
{
	memset(&out, 0, sizeof(out));
	u32 nameLen = (u32)strlen(name);
	if (!nameLen || nameLen >= 64 || len > nvramMaxVarBytes)
		return NvramStatus::unsupported;

	struct nvramVar old;
	NvramStatus f = nvramFind(b, name, system, old);
	if (f == NvramStatus::ambiguous)
		return f;
	bool hasOld = f == NvramStatus::ok;
	if (hasOld)
		attrs = old.attrs;

	u32 size = varHeaderSize + nameLen + 1 + len;
	/* Nvram::apply: the limits of each kind, counted on the active
	 * variables after the change; then it must fit in place. */
	u32 sysUsed = b.systemUsed, comUsed = b.commonUsed;
	if (hasOld) {
		if (system)
			sysUsed -= old.size;
		else
			comUsed -= old.size;
	}
	if (system ? sysUsed + size > b.systemSize
		   : comUsed + size > b.commonSize)
		return NvramStatus::noSpace;
	if (b.used + size > b.usableEnd)
		return NvramStatus::noSpace;

	if (hasOld) {
		struct nvramWrite &w = out.w[out.count++];
		w.offset = old.offset + 2;
		w.len = 1;
		w.bytes[0] = (u8)(old.state & varInDeletedTransition);
	}

	struct nvramWrite &n = out.w[out.count++];
	n.offset = b.used;
	n.len = size;
	u8 *h = n.bytes;
	put16(h, varStart);
	h[2] = varAdded;
	h[3] = 0;
	put32(h + 4, attrs);
	put32(h + 8, nameLen + 1);
	put32(h + 12, len);
	memcpy(h + 16, system ? systemGuid : commonGuid, 16);
	put32(h + 32, crc32Ieee(data, len));
	memcpy(h + varHeaderSize, name, nameLen);
	h[varHeaderSize + nameLen] = 0;
	memcpy(h + varHeaderSize + nameLen + 1, data, len);
	out.newOffset = b.used;

	if (hasOld) {
		struct nvramWrite &w = out.w[out.count++];
		w.offset = old.offset + 2;
		w.len = 1;
		w.bytes[0] = (u8)(old.state & varInDeletedTransition &
				  varDeleted);
	}
	return NvramStatus::ok;
}

NvramStatus nvramCheckPlan(const u8 *bank, const struct nvramPlan &plan,
			   const char *name, bool system, const u8 *data,
			   u32 len, u8 *scratch)
{
	memcpy(scratch, bank, nvramBankSize);
	for (u32 i = 0; i < plan.count; i++) {
		const struct nvramWrite &w = plan.w[i];
		if (w.offset < storeHeaderSize || w.offset + w.len > nvramBankSize)
			return NvramStatus::unsupported;
		for (u32 k = 0; k < w.len; k++) {
			u8 &cell = scratch[w.offset + k];
			if ((cell & w.bytes[k]) != w.bytes[k])
				return NvramStatus::unsupported; /* sets bits */
			cell &= w.bytes[k];
		}
	}

	struct nvramBank before, after;
	if (nvramParse(bank, before) != NvramStatus::ok ||
	    nvramParse(scratch, after) != NvramStatus::ok)
		return NvramStatus::badVar;
	if (after.generation != before.generation ||
	    after.count != before.count + 1 || after.used <= before.used)
		return NvramStatus::badVar;

	struct nvramVar v;
	if (nvramFind(after, name, system, v) != NvramStatus::ok ||
	    v.offset != plan.newOffset || v.dataLen != len ||
	    memcmp(v.data, data, len))
		return NvramStatus::badVar;

	/* Every other active variable is still there, byte for byte. */
	bool same = true;
	walk(before, [&](const struct nvramVar &o) {
		if (o.state != varAdded ||
		    (o.system == system && nameIs(o, name)))
			return true;
		struct nvramVar n;
		if (!readVar(scratch, o.offset, n) || n.state != varAdded ||
		    n.size != o.size ||
		    memcmp(scratch + o.offset, bank + o.offset, o.size))
			same = false;
		return same;
	});
	return same ? NvramStatus::ok : NvramStatus::badVar;
}
