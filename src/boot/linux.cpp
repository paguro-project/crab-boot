// SPDX-License-Identifier: GPL-2.0
/*
 * Linux handoff, see linux.h. From Documentation/arch/arm64/booting.rst:
 *  - Image header: text_offset at 0x08, image_size at 0x10, flags at 0x18
 *    (bit 0: big endian; bit 3: may be placed anywhere in RAM), magic
 *    "ARM\x64" (0x644d5241) at 0x38, all little endian;
 *  - the Image goes text_offset bytes above a 2 MiB aligned base;
 *  - the dtb 8-byte aligned, at most 2 MiB, in its own 2 MiB region;
 *  - the initrd anywhere in RAM, outside the kernel and the dtb;
 *  - entry with x0 = dtb, x1..x3 = 0, DAIF masked, MMU off, the loaded
 *    ranges cleaned to the point of coherency, I-cache invalidated.
 * RAM is iBoot's (bootArgs physBase and memSize); everything below
 * topOfKernelData (iBoot's data, the ADT, bootArgs, crab-boot) is
 * reserved in the device tree.
 */

#include "linux.h"
#include "atc.h"
#include "dt.h"
#include "printf.h"
#include "string.h"

extern "C" {
#include "libfdt/libfdt.h"
}

constexpr u64 sz2M = 0x200000ull;
constexpr u32 dtbSlack = 0x40000; /* room for dt.cpp and the PHY tunables */
constexpr u32 imageMagic = 0x644d5241;

static u64 alignUp(u64 v, u64 a)
{
	return (v + a - 1) & ~(a - 1);
}

static u64 le64(const u8 *p)
{
	u64 v = 0;
	for (int i = 7; i >= 0; i--)
		v = v << 8 | p[i];
	return v;
}

static void cleanInvalDcache(u64 start, u64 size)
{
	u64 ctr;
	__asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
	u64 line = 4ull << ((ctr >> 16) & 0xf); /* CTR_EL0.DminLine */
	for (u64 a = start & ~(line - 1); a < start + size; a += line)
		__asm__ volatile("dc civac, %0" : : "r"(a) : "memory");
	__asm__ volatile("dsb sy" : : : "memory");
}

/*
 * Options crab-boot adds when the entry lacks them, because of what it
 * does not do yet rather than as a policy:
 *  - maxcpus=1: the secondary cores are not released (the device tree's
 *    spin-table cpu-release-addr stays 0);
 *  - pd_ignore_unused, clk_ignore_unused: the display's power domains
 *    and clocks have no driver claiming them under simpledrm, and would
 *    be switched off with the panel.
 */
static const char *const requiredArgs[] = { "maxcpus=", "pd_ignore_unused",
					     "clk_ignore_unused" };
static const char *const requiredValue[] = { "maxcpus=1", "pd_ignore_unused",
					      "clk_ignore_unused" };
static char gArgs[512];
static char gNote[64];

/* True if `opts` has a word starting with `key` ("maxcpus=" or a flag). */
static bool hasArg(const char *opts, const char *key)
{
	u32 kl = (u32)strlen(key);
	bool flag = key[kl - 1] != '=';
	for (const char *p = opts; *p;) {
		while (*p == ' ')
			p++;
		const char *w = p;
		while (*p && *p != ' ')
			p++;
		u32 wl = (u32)(p - w);
		if (wl >= kl && !memcmp(w, key, kl) && (!flag || wl == kl))
			return true;
	}
	return false;
}

static const char *bootArgsFor(const char *opts)
{
	u32 n = (u32)strlen(opts);
	if (n >= sizeof(gArgs))
		n = sizeof(gArgs) - 1;
	memcpy(gArgs, opts, n);
	gArgs[n] = 0;
	for (u32 i = 0; i < sizeof(requiredArgs) / sizeof(requiredArgs[0]);
	     i++) {
		if (hasArg(gArgs, requiredArgs[i]))
			continue;
		u32 add = (u32)strlen(requiredValue[i]);
		if (n + 1 + add >= sizeof(gArgs))
			break;
		if (n)
			gArgs[n++] = ' ';
		memcpy(gArgs + n, requiredValue[i], add + 1);
		n += add;
	}
	return gArgs;
}

const char *linuxNote()
{
	return gNote;
}

const char *linuxBootArgs()
{
	return gArgs;
}

static linuxStatusFn gStatus;
static const char *gWhat;

static void progress(void *, u32 done, u32 total)
{
	if (gStatus)
		gStatus(gWhat, done, total);
}

static bool loadFile(const struct fatVolume &v, const char *path,
		     const char *what, u64 dst, u64 maxBytes,
		     struct fatEntry &f, const char **err)
{
	if (!fatLookup(v, path, f) || f.dir || !f.size) {
		*err = "file not found on the partition";
		return false;
	}
	if (f.size > maxBytes) {
		*err = "file larger than its place in memory";
		return false;
	}
	gWhat = what;
	if (!fatReadAll(v, f, (u8 *)(uintptrT)dst, progress, nullptr)) {
		*err = "read error";
		return false;
	}
	return true;
}

/* True if [a, a+as) and [b, b+bs) overlap. */
static bool overlaps(u64 a, u64 as, u64 b, u64 bs)
{
	return a < b + bs && b < a + as;
}

bool linuxLoad(const struct bootArgs *ba, u64 crabEnd, u64 loadEnd,
	       const struct fatVolume &v, const struct blsEntry &e,
	       struct linuxLayout &l, linuxStatusFn status, const char **err)
{
	gStatus = status;
	memset(&l, 0, sizeof(l));

	/* Image header first: it says how much room the kernel needs. */
	struct fatEntry kf;
	if (!fatLookup(v, e.linux, kf) || kf.dir || kf.size < 64) {
		*err = "kernel file not found";
		return false;
	}
	u8 h[64];
	if (fatRead(v, kf, 0, h, sizeof(h)) != sizeof(h)) {
		*err = "kernel header read error";
		return false;
	}
	u32 magic = h[0x38] | h[0x39] << 8 | h[0x3a] << 16 | (u32)h[0x3b] << 24;
	if (magic != imageMagic) {
		*err = "not an arm64 Image (bad magic; a compressed vmlinuz?)";
		return false;
	}
	u64 textOffset = le64(h + 0x08);
	u64 imageSize = le64(h + 0x10);
	u64 flags = le64(h + 0x18);
	if (!imageSize) {
		*err = "Image without image_size (kernel older than 3.17)";
		return false;
	}
	if (flags & 1) {
		*err = "big-endian kernel";
		return false;
	}
	if (imageSize < kf.size)
		imageSize = kf.size;

	/* Device tree: the entry's, required on Apple machines. */
	struct fatEntry df;
	if (!e.devicetree[0] || !fatLookup(v, e.devicetree, df) || df.dir ||
	    !df.size) {
		*err = e.devicetree[0] ? "device tree file not found"
				       : "the entry names no devicetree";
		return false;
	}
	struct fatEntry inf = {};
	if (e.initrd[0] && (!fatLookup(v, e.initrd, inf) || inf.dir)) {
		*err = "initrd file not found";
		return false;
	}

	/* Layout above topOfKernelData. */
	u64 base = alignUp(ba->topOfKernelData, sz2M);
	if (base < crabEnd)
		base = alignUp(crabEnd, sz2M);
	l.ramBase = ba->physBase;
	l.ramEnd = ba->physBase + ba->memSize;
	l.kernel = base + textOffset;
	l.kernelSize = imageSize;
	l.dtb = alignUp(l.kernel + imageSize, sz2M);
	l.dtbSize = df.size + dtbSlack;
	l.initrd = l.dtb + sz2M;
	l.initrdSize = inf.size;
	l.rsvBase = ba->physBase;
	l.rsvSize = base - ba->physBase;
	if (l.dtbSize > sz2M) {
		*err = "device tree larger than 2 MiB";
		return false;
	}
	/* The raw dtb is read into the initrd's place first, then opened
	 * into its own; the initrd comes after. */
	u64 top = l.initrd + (inf.size > df.size ? inf.size : df.size);
	if (top > l.ramEnd || (loadEnd && top > loadEnd)) {
		*err = "kernel, device tree and initrd do not fit in RAM";
		return false;
	}
	u64 fbBase = ba->video.base & ~3ull;
	u64 fbSize = ba->video.rowBytes * ba->video.height;
	if (overlaps(base, top - base, fbBase, fbSize)) {
		*err = "the load area overlaps the framebuffer";
		return false;
	}

	struct fatEntry f;
	if (!loadFile(v, e.linux, "kernel", l.kernel, imageSize, f, err))
		return false;
	if (!loadFile(v, e.devicetree, "device tree", l.initrd, sz2M, f, err))
		return false;
	void *fdt = (void *)(uintptrT)l.dtb;
	int r = fdt_open_into((const void *)(uintptrT)l.initrd, fdt,
			      (int)l.dtbSize);
	if (r < 0) {
		*err = fdt_strerror(r);
		return false;
	}
	if (inf.size &&
	    !loadFile(v, e.initrd, "initrd", l.initrd, inf.size, f, err))
		return false;

	u32 depth = (u32)(ba->video.depth & 0xff);
	struct dtParams p = {
		.memBase = l.ramBase,
		.memSize = l.ramEnd - l.ramBase,
		.rsvBase = l.rsvBase,
		.rsvSize = l.rsvSize,
		.initrdStart = inf.size ? l.initrd : 0,
		.initrdEnd = inf.size ? l.initrd + inf.size : 0,
		.bootargs = bootArgsFor(e.options),
		.fbBase = fbBase,
		.fbSize = fbSize,
		.fbWidth = (u32)ba->video.width,
		.fbHeight = (u32)ba->video.height,
		.fbStride = (u32)ba->video.rowBytes,
		.fbFormat = depth == 30 ? "x2r10g10b10" : "x8r8g8b8",
	};
	const char *where;
	r = dtPrepare(fdt, &p, &where);
	if (r < 0) {
		*err = where ? where : fdt_strerror(r);
		return false;
	}
	/* USB-C PHY calibration from the ADT (atc.h); never fatal. */
	struct adt adt;
	bool haveAdt = adtInit(&adt,
			       (const void *)(uintptrT)baKvaToPa(ba, ba->deviceTree),
			       ba->deviceTreeSize);
	struct atcResult atc = dtSetAtcTunables(fdt, haveAdt ? &adt : nullptr);
	if (atc.err)
		snprintf(gNote, sizeof(gNote), "USB-C PHY: %u ok, %s", atc.phys,
			 atc.err);
	else if (atc.phys)
		snprintf(gNote, sizeof(gNote), "USB-C PHY: %u ok (%u tunables)",
			 atc.phys, atc.triples);
	else
		gNote[0] = 0;

	r = fdt_pack(fdt);
	if (r < 0) {
		*err = fdt_strerror(r);
		return false;
	}

	cleanInvalDcache(l.kernel, l.kernelSize);
	cleanInvalDcache(l.dtb, l.dtbSize);
	if (inf.size)
		cleanInvalDcache(l.initrd, l.initrdSize);
	return true;
}

void linuxStart(const struct linuxLayout &l)
{
	register u64 x0 __asm__("x0") = l.dtb;
	register u64 x1 __asm__("x1") = 0;
	register u64 x2 __asm__("x2") = 0;
	register u64 x3 __asm__("x3") = 0;
	register u64 x4 __asm__("x4") = l.kernel;

	__asm__ volatile("msr daifset, #0xf\n"
			 "ic iallu\n"
			 "dsb sy\n"
			 "isb\n"
			 "br x4\n"
			 :
			 : "r"(x0), "r"(x1), "r"(x2), "r"(x3), "r"(x4)
			 : "memory");
	__builtin_unreachable();
}
