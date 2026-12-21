// SPDX-License-Identifier: GPL-2.0
/*
 * Boot Loader Specification entries, see bls.h. Keys from the type #1
 * section of the specification: title, version, sort-key, linux,
 * initrd, devicetree, options, efi, architecture (machine-id and
 * devicetree-overlay are not used yet).
 */

#include "bls.h"
#include "string.h"

constexpr u32 maxConfs = 32;
constexpr u32 maxConfBytes = 4096;

static char confNames[maxConfs][64];
static u32 confCount;
alignas(64) static u8 confBuf[maxConfBytes];

static bool isSpace(char c)
{
	return c == ' ' || c == '\t' || c == '\r';
}

static bool isDigit(char c)
{
	return c >= '0' && c <= '9';
}

static void copyStr(char *dst, u32 size, const char *src, u32 len)
{
	if (len >= size)
		len = size - 1;
	memcpy(dst, src, len);
	dst[len] = 0;
}

/* Case-insensitive prefix / suffix tests on ASCII names. */
static char lower(char c)
{
	return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static bool hasPrefix(const char *s, const char *p)
{
	for (; *p; s++, p++)
		if (lower(*s) != lower(*p))
			return false;
	return true;
}

static bool hasSuffix(const char *s, const char *x)
{
	u32 ls = (u32)strlen(s), lx = (u32)strlen(x);
	return ls >= lx && fatNameEq(s + ls - lx, x);
}

int blsVersionCmp(const char *a, const char *b)
{
	while (*a && *b) {
		if (isDigit(*a) && isDigit(*b)) {
			while (*a == '0')
				a++;
			while (*b == '0')
				b++;
			u32 la = 0, lb = 0;
			while (isDigit(a[la]))
				la++;
			while (isDigit(b[lb]))
				lb++;
			if (la != lb)
				return la < lb ? -1 : 1;
			int c = memcmp(a, b, la);
			if (c)
				return c < 0 ? -1 : 1;
			a += la;
			b += lb;
			continue;
		}
		if (*a != *b)
			return (u8)*a < (u8)*b ? -1 : 1;
		a++;
		b++;
	}
	return *a ? 1 : *b ? -1 : 0;
}

static bool collectConf(void *user, const struct fatEntry &e)
{
	if (e.dir || !hasSuffix(e.name, ".conf") || confCount >= maxConfs)
		return true;
	u32 len = (u32)strlen(e.name) - 5;
	copyStr(confNames[confCount++], sizeof(confNames[0]), e.name, len);
	return true;
}

/* Fills `e` from one .conf file. False if the entry is not one crab-boot
 * could start (another architecture, an EFI program, no kernel). */
static bool parseConf(struct blsEntry &e, char *text)
{
	bool efi = false, otherArch = false;
	for (char *line = text; *line;) {
		char *end = line;
		while (*end && *end != '\n')
			end++;
		char *next = *end ? end + 1 : end;
		*end = 0;

		char *k = line;
		while (isSpace(*k))
			k++;
		char *ke = k;
		while (*ke && !isSpace(*ke))
			ke++;
		char *val = ke;
		while (isSpace(*val))
			val++;
		char *ve = val + strlen(val);
		while (ve > val && isSpace(ve[-1]))
			ve--;
		u32 kl = (u32)(ke - k), vl = (u32)(ve - val);

		auto is = [&](const char *key) {
			return kl == strlen(key) && !memcmp(k, key, kl);
		};
		if (!kl || *k == '#')
			;
		else if (is("title"))
			copyStr(e.title, sizeof(e.title), val, vl);
		else if (is("version"))
			copyStr(e.version, sizeof(e.version), val, vl);
		else if (is("sort-key"))
			copyStr(e.sortKey, sizeof(e.sortKey), val, vl);
		else if (is("linux"))
			copyStr(e.linux, sizeof(e.linux), val, vl);
		else if (is("initrd") && !e.initrd[0])
			copyStr(e.initrd, sizeof(e.initrd), val, vl);
		else if (is("devicetree"))
			copyStr(e.devicetree, sizeof(e.devicetree), val, vl);
		else if (is("efi"))
			efi = true;
		else if (is("architecture"))
			otherArch = !(vl == 4 && hasPrefix(val, "aa64"));
		else if (is("options")) {
			/* Several options lines are joined with a space. */
			u32 have = (u32)strlen(e.options);
			if (have && have + 1 < sizeof(e.options))
				e.options[have++] = ' ';
			copyStr(e.options + have, sizeof(e.options) - have, val,
				vl);
		}
		line = next;
	}
	if (otherArch || (!e.linux[0] && efi) || !e.linux[0])
		return false;
	return true;
}

static void checkKernel(const struct fatVolume &v, struct blsEntry &e)
{
	struct fatEntry f;
	if (fatLookup(v, e.linux, f) && !f.dir && f.size) {
		e.kernelBytes = f.size;
		e.missing = false;
	} else {
		e.missing = true;
	}
}

struct fallbackCtx {
	const char *dir;
	struct blsEntry *out;
	u32 max, *count, part, *found;
};

/* Kernel images by name: Image, Image-6.19, vmlinuz-linux, ... */
static bool collectKernel(void *user, const struct fatEntry &e)
{
	struct fallbackCtx &c = *static_cast<struct fallbackCtx *>(user);
	if (e.dir || !e.size || *c.count >= c.max)
		return *c.count < c.max;
	if (!hasPrefix(e.name, "vmlinuz") && !hasPrefix(e.name, "Image"))
		return true;
	struct blsEntry &b = c.out[(*c.count)++];
	memset(&b, 0, sizeof(b));
	copyStr(b.id, sizeof(b.id), e.name, (u32)strlen(e.name));
	copyStr(b.title, sizeof(b.title), e.name, (u32)strlen(e.name));
	const char *dash = e.name;
	while (*dash && *dash != '-')
		dash++;
	if (*dash)
		copyStr(b.version, sizeof(b.version), dash + 1,
			(u32)strlen(dash + 1));
	u32 dl = (u32)strlen(c.dir);
	copyStr(b.linux, sizeof(b.linux), c.dir, dl);
	copyStr(b.linux + dl, sizeof(b.linux) - dl, e.name,
		(u32)strlen(e.name));
	b.part = c.part;
	b.kernelBytes = e.size;
	b.fallback = true;
	(*c.found)++;
	return true;
}

bool blsScan(const struct fatVolume &v, u32 part, struct blsEntry *out,
	     u32 max, u32 *count, struct blsPartInfo &info)
{
	memset(&info, 0, sizeof(info));
	struct fatEntry dir;
	confCount = 0;
	if (fatLookup(v, "/loader/entries", dir) && dir.dir) {
		info.hasDir = true;
		if (!fatList(v, &dir, collectConf, nullptr))
			return false;
	}
	for (u32 i = 0; i < confCount && *count < max; i++) {
		char path[96];
		u32 n = (u32)strlen(confNames[i]);
		if (n + 22 > sizeof(path))
			continue;
		memcpy(path, "/loader/entries/", 16);
		memcpy(path + 16, confNames[i], n);
		memcpy(path + 16 + n, ".conf", 6);
		struct fatEntry f;
		if (!fatLookup(v, path, f) || f.dir)
			continue;
		u32 got = fatRead(v, f, 0, confBuf, maxConfBytes - 1);
		confBuf[got] = 0;
		info.entries++;

		struct blsEntry &e = out[*count];
		memset(&e, 0, sizeof(e));
		copyStr(e.id, sizeof(e.id), confNames[i], n);
		if (!parseConf(e, (char *)confBuf)) {
			info.skipped++;
			continue;
		}
		if (!e.title[0])
			copyStr(e.title, sizeof(e.title), e.id, n);
		e.part = part;
		checkKernel(v, e);
		(*count)++;
		info.found++;
	}
	if (info.entries)
		return true;

	/* No entries: kernel images by name, in the root and /boot. */
	struct fallbackCtx c = { "/", out, max, count, part, &info.found };
	if (!fatList(v, nullptr, collectKernel, &c))
		return false;
	struct fatEntry boot;
	if (fatLookup(v, "/boot", boot) && boot.dir) {
		c.dir = "/boot/";
		fatList(v, &boot, collectKernel, &c);
	}
	return true;
}

/* True if a sorts before b. */
static bool before(const struct blsEntry &a, const struct blsEntry &b)
{
	/* Startable entries first, those from entry files before the ones
	 * found by file name. */
	if (a.missing != b.missing)
		return !a.missing;
	if (a.fallback != b.fallback)
		return !a.fallback;
	bool ka = a.sortKey[0], kb = b.sortKey[0];
	if (ka != kb)
		return ka;
	if (ka) {
		int c = strcmp(a.sortKey, b.sortKey);
		if (c)
			return c < 0;
		c = blsVersionCmp(a.version, b.version);
		if (c)
			return c > 0;
	}
	/* Newest first: ids usually carry the kernel version. */
	return blsVersionCmp(a.id, b.id) > 0;
}

void blsSort(struct blsEntry *e, u32 n)
{
	for (u32 i = 1; i < n; i++) {
		struct blsEntry t = e[i];
		u32 j = i;
		while (j && before(t, e[j - 1])) {
			e[j] = e[j - 1];
			j--;
		}
		e[j] = t;
	}
}
