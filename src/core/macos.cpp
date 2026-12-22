// SPDX-License-Identifier: GPL-2.0
/*
 * macOS installs and the one-shot NVRAM boot choice (macos.h). The scan
 * follows asahi-nvram asahi-bless/src/lib.rs (get_boot_candidates,
 * scan_volume, set_boot_volume with next = true); the NVRAM handling
 * apple-nvram/src/v3.rs (storage/nvram.h).
 *
 * Built with CRAB_NVRAM_WRITE=0 everything is done up to the flash
 * write, which is only logged: a dry run.
 */
#include "macos.h"

#include "adt.h"
#include "ans.h"
#include "apfs.h"
#include "crumb.h"
#include "drive.h"
#include "gpt.h"
#include "nvram.h"
#include "printf.h"
#include "progress.h"
#include "spiNor.h"
#include "string.h"

#ifndef CRAB_NVRAM_WRITE
#define CRAB_NVRAM_WRITE 1
#endif

namespace {

constexpr char nextVar[] = "alt-boot-volume";
constexpr char bootVar[] = "boot-volume";
/* The GPT types APFS (7C3457EF-0000-11AA-...) and iSCPreboot
 * (69646961-6700-11AA-...) printed from their on-disk bytes. */
constexpr char apfsPrefix[] = "EF57347C-0000-AA11-AA11-00306543ECAC";
constexpr char iscPrefix[] = "61696469-0067-AA11-AA11-00306543ECAC";
constexpr u32 maxKnown = 12;
constexpr u32 guidLen = 36;

bool gScanned;
struct macosTarget gTargets[macosMaxTargets];
u32 gCount;
const char *gNote;

/* What boot-volume may name: the internal SSD's APFS and iSCPreboot
 * partitions, and every volume group seen, internal and external. On
 * this machine, booted from the external macOS, it was observed as
 * <iSCPreboot type>:<internal iSCPreboot partition>:<external volume
 * group>: iBoot reaches an external system through the internal
 * iSCPreboot. asahi-bless writes <APFS type>:<APFS partition>:<group>
 * for an internal one; both forms print GUIDs from their bytes. */
char gParts[gptMaxParts][guidLen + 1];
u32 gPartCount;
char gGroups[maxKnown][guidLen + 1];
u32 gGroupCount;

/* The NVRAM: partition, active bank and its copy. */
struct spiNorNvram gNor;
bool gNvOk;      /* read, parsed, boot-volume recognised */
u32 gBankAt;     /* flash offset of the active bank */
alignas(64) u8 gBank[nvramBankSize];
alignas(64) u8 gScratch[nvramBankSize];

void guidText(char *out, const u8 *g)
{
	static const char hex[] = "0123456789ABCDEF";
	u32 o = 0;
	for (u32 i = 0; i < 16; i++) {
		if (i == 4 || i == 6 || i == 8 || i == 10)
			out[o++] = '-';
		out[o++] = hex[g[i] >> 4];
		out[o++] = hex[g[i] & 0xf];
	}
	out[o] = 0;
}

void valueText(char *out, u32 len, const u8 *part, const u8 *vg)
{
	char p[40], v[40];
	guidText(p, part);
	guidText(v, vg);
	snprintf(out, len, "%s:%s:%s", apfsPrefix, p, v);
}

/* The APFS containers of one disk. */
void scanDisk(gptReadFn read, void *ctx, u32 blockSize,
	      const struct gptTable &t, bool internal)
{
	for (u32 k = 0; k < t.count; k++) {
		const struct gptPart &p = t.parts[k];
		if (p.type != GptType::apfs)
			continue;
		struct apfsSource src = { read, ctx, blockSize, p.firstLba,
					  p.lastLba - p.firstLba + 1 };
		static struct apfsGroup groups[apfsMaxGroups];
		u32 n = 0;
		ApfsStatus st = apfsScan(src, groups, apfsMaxGroups, &n);
		printf("macos: %s part. %u: %s, %u volume group%s\n",
		       internal ? "internal" : "external", p.index,
		       apfsStatusName(st), n, n == 1 ? "" : "s");
		if (st != ApfsStatus::ok)
			continue;
		for (u32 g = 0; g < n; g++) {
			char value[112];
			valueText(value, sizeof(value), p.guid, groups[g].uuid);
			printf("macos:   \"%s\"%s, %u volumes: %s\n",
			       groups[g].name,
			       groups[g].hasSystem ? "" : " (no System)",
			       groups[g].volumes, value);
			if (gGroupCount < maxKnown)
				guidText(gGroups[gGroupCount++], groups[g].uuid);
			if (!internal || !groups[g].hasSystem ||
			    gCount >= macosMaxTargets)
				continue;
			struct macosTarget &m = gTargets[gCount++];
			snprintf(m.name, sizeof(m.name), "%s",
				 groups[g].name[0] ? groups[g].name : "macOS");
			snprintf(m.value, sizeof(m.value), "%s", value);
			m.internal = true;
		}
	}
}

void scanInternal(const struct bootArgs *ba)
{
	const char *why = nullptr;
	progressReport(0, 0, "Internal SSD: starting the controller");
	if (!ansOpen(ba, &why)) {
		printf("macos: internal SSD: %s\n", why);
		gNote = "The internal SSD could not be read.";
		return;
	}
	progressReport(0, 0, "Internal SSD: reading the partitions");
	crumb(13);
	static struct gptTable t;
	GptStatus st = gptRead(ansRead, nullptr, ansBlockSize(), ansBlocks(), t);
	printf("macos: internal gpt: %s, %u partitions\n", gptStatusName(st),
	       t.count);
	if (st == GptStatus::ok) {
		for (u32 k = 0; k < t.count; k++) {
			const struct gptPart &p = t.parts[k];
			char g[guidLen + 1];
			guidText(g, p.guid);
			printf("macos:   %2u %-16s %s \"%s\"\n", p.index,
			       gptTypeName(p.type), g, p.name);
			if (p.type == GptType::apfs || p.type == GptType::appleIsc)
				memcpy(gParts[gPartCount++], g, sizeof(g));
		}
		crumb(14);
		scanDisk(ansRead, nullptr, ansBlockSize(), t, true);
	}
	ansClose();
	crumb(16);
	if (!gCount)
		gNote = st == GptStatus::ok
				? "No macOS found on the internal SSD."
				: "The internal SSD has no readable partition table.";
}

void scanExternal(void)
{
	gptReadFn read;
	void *ctx;
	u32 bs;
	const struct gptTable *t;
	crumb(17);
	if (driveBlocks(&read, &ctx, &bs, &t))
		scanDisk(read, ctx, bs, *t, false);
}

bool readBank(u32 at, u8 *buf)
{
	return spiNorRead(at, buf, nvramBankSize);
}

/* Logs a variable's value (text). */
void logVar(const struct nvramBank &b, const char *name)
{
	struct nvramVar v;
	NvramStatus st = nvramFind(b, name, true, v);
	if (st != NvramStatus::ok) {
		printf("nvram: %s: %s\n", name,
		       st == NvramStatus::empty ? "not set"
						: nvramStatusName(st));
		return;
	}
	printf("nvram: %s = \"%.*s\" (attrs 0x%x, at 0x%x)\n", name,
	       (int)v.dataLen, (const char *)v.data, v.attrs, v.offset);
}

bool listed(const char (*list)[guidLen + 1], u32 n, const char *s)
{
	for (u32 i = 0; i < n; i++)
		if (!memcmp(list[i], s, guidLen))
			return true;
	return false;
}

/* boot-volume in one of the two forms, naming an internal partition and
 * a volume group the scan found. */
bool bootVolumeKnown(const struct nvramBank &b)
{
	struct nvramVar v;
	if (nvramFind(b, bootVar, true, v) != NvramStatus::ok ||
	    v.dataLen != 3 * guidLen + 2)
		return false;
	const char *s = (const char *)v.data;
	if (s[guidLen] != ':' || s[2 * guidLen + 1] != ':')
		return false;
	bool apfs = !memcmp(s, apfsPrefix, guidLen);
	bool isc = !memcmp(s, iscPrefix, guidLen);
	bool part = listed(gParts, gPartCount, s + guidLen + 1);
	bool group = listed(gGroups, gGroupCount, s + 2 * guidLen + 2);
	printf("nvram: boot-volume: %s type, %s partition, %s volume group\n",
	       apfs ? "APFS" : isc ? "iSCPreboot" : "unknown",
	       part ? "internal" : "unknown", group ? "a known" : "an unknown");
	return (apfs || isc) && part && group;
}

bool varIs(const struct nvramBank &b, const char *name, const char *value)
{
	struct nvramVar v;
	u32 len = (u32)strlen(value);
	return nvramFind(b, name, true, v) == NvramStatus::ok &&
	       v.dataLen == len && !memcmp(v.data, value, len);
}

void scanNvram(const struct bootArgs *ba)
{
	struct adt adt;
	if (!adtInit(&adt, (const void *)(uintptrT)baKvaToPa(ba, ba->deviceTree),
		     ba->deviceTreeSize))
		return;
	const char *why = nullptr;
	progressReport(0, 0, "Reading the NVRAM");
	crumb(18);
	if (!spiNorOpen(&adt, gNor, &why)) {
		printf("nvram: %s\n", why);
		return;
	}
	u32 banks = (u32)(gNor.size / nvramBankSize);
	s32 best = -1;
	u32 bestGen = 0;
	bool tie = false;
	for (u32 i = 0; i < banks; i++) {
		u8 hdr[24];
		u32 at = (u32)gNor.offset + i * nvramBankSize;
		u32 gen;
		if (!spiNorRead(at, hdr, sizeof(hdr))) {
			printf("nvram: bank %u: read failed\n", i);
			return;
		}
		if (!nvramBankGeneration(hdr, &gen)) {
			printf("nvram: bank %u: not in use\n", i);
			continue;
		}
		printf("nvram: bank %u: generation %u\n", i, gen);
		if (best < 0 || gen > bestGen) {
			best = (s32)i;
			bestGen = gen;
			tie = false;
		} else if (gen == bestGen) {
			tie = true;
		}
	}
	if (best < 0 || tie) {
		printf("nvram: %s\n", best < 0 ? "no v3 bank"
					       : "two banks share a generation");
		return;
	}
	crumb(19);
	gBankAt = (u32)gNor.offset + (u32)best * nvramBankSize;
	if (!readBank(gBankAt, gBank)) {
		printf("nvram: bank read failed\n");
		return;
	}
	crumb(20);
	struct nvramBank b;
	NvramStatus st = nvramParse(gBank, b);
	printf("nvram: active bank %d at 0x%x: %s, %u variables, %u of %u "
	       "bytes used, system %u/%u, common %u/%u\n",
	       best, gBankAt, nvramStatusName(st), b.count, b.used,
	       b.usableEnd, b.systemUsed, b.systemSize, b.commonUsed,
	       b.commonSize);
	if (st != NvramStatus::ok)
		return;
	logVar(b, bootVar);
	logVar(b, nextVar);

	if (bootVolumeKnown(b)) {
		printf("nvram: boot-volume names what the scan found: format "
		       "confirmed\n");
		gNvOk = true;
		return;
	}
	printf("nvram: boot-volume does not name what the scan found: no "
	       "write will be made\n");
}

} // namespace

void macosScan(const struct bootArgs *ba)
{
	if (gScanned)
		return;
	gScanned = true;
	scanInternal(ba);
	scanExternal();
	scanNvram(ba);
	crumb(21);
	printf("macos: %u install%s listed, NVRAM %s\n", gCount,
	       gCount == 1 ? "" : "s", gNvOk ? "ready" : "not writable");
}

u32 macosCount(void)
{
	return gCount;
}

const struct macosTarget *macosGet(u32 i)
{
	return i < gCount ? &gTargets[i] : nullptr;
}

const char *macosNote(void)
{
	return gNote;
}

const char *macosBootNext(u32 i)
{
	const struct macosTarget *m = macosGet(i);
	if (!m)
		return "No such macOS install.";
	if (!gNvOk)
		return "The NVRAM could not be read safely: use Apple's "
		       "startup options (hold the power button).";

	/* The flash again: something may have changed since the scan. */
	if (!readBank(gBankAt, gBank))
		return "The NVRAM could not be read.";
	struct nvramBank b;
	if (nvramParse(gBank, b) != NvramStatus::ok)
		return "The NVRAM bank no longer parses.";
	if (varIs(b, nextVar, m->value)) {
		printf("nvram: alt-boot-volume already names \"%s\"\n",
		       m->name);
		return nullptr;
	}

	const u8 *data = (const u8 *)m->value;
	u32 len = (u32)strlen(m->value);
	static struct nvramPlan plan;
	NvramStatus st = nvramPlanSet(b, nextVar, true, data, len, 0, plan);
	if (st != NvramStatus::ok) {
		printf("nvram: plan: %s\n", nvramStatusName(st));
		return st == NvramStatus::noSpace
			       ? "The NVRAM bank is full: crab-boot does not "
				 "start a new one."
			       : "The NVRAM change could not be planned.";
	}
	st = nvramCheckPlan(gBank, plan, nextVar, true, data, len, gScratch);
	if (st != NvramStatus::ok) {
		printf("nvram: plan check: %s\n", nvramStatusName(st));
		return "The NVRAM change failed its check: nothing written.";
	}
	for (u32 w = 0; w < plan.count; w++)
		printf("nvram: write %u: %u bytes at bank 0x%x (flash 0x%x)\n",
		       w, plan.w[w].len, plan.w[w].offset,
		       gBankAt + plan.w[w].offset);

	if (!CRAB_NVRAM_WRITE) {
		printf("nvram: dry run: alt-boot-volume = \"%s\" not written\n",
		       m->value);
		return "Dry run: this build does not write the NVRAM.";
	}

	for (u32 w = 0; w < plan.count; w++)
		if (!spiNorProgram(gBankAt + plan.w[w].offset,
				   plan.w[w].bytes, plan.w[w].len)) {
			printf("nvram: write %u failed\n", w);
			return "The NVRAM write failed (the previous value "
			       "stays valid).";
		}

	if (!readBank(gBankAt, gBank) || nvramParse(gBank, b) != NvramStatus::ok ||
	    !varIs(b, nextVar, m->value)) {
		printf("nvram: read back does not show the new value\n");
		return "The NVRAM did not read back as written.";
	}
	printf("nvram: alt-boot-volume = \"%s\" written and verified\n",
	       m->value);
	return nullptr;
}
