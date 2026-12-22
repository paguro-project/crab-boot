// SPDX-License-Identifier: GPL-2.0
/*
 * Host test for src/storage/nvram.cpp: synthetic v3 banks laid out like
 * asahi-nvram apple-nvram/src/v3.rs writes them, a plan to set
 * alt-boot-volume applied the way NOR flash takes it (bit-wise AND), and
 * the result parsed again.
 *
 *   c++ -std=c++23 -Isrc/core -Isrc/storage tests/host/nvram_test.cpp \
 *       src/storage/nvram.cpp src/core/crc32.cpp -o build/nvram_test
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "crc32.h"
#include "nvram.h"

namespace {

int gFails;

void check(bool ok, const char *what)
{
	printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok)
		gFails++;
}

const u8 systemGuid[16] = { 0x40, 0xa0, 0xdd, 0xd2, 0x77, 0xf8, 0x43, 0x92,
			    0xb4, 0xa3, 0x1e, 0x73, 0x04, 0x20, 0x65, 0x16 };
const u8 commonGuid[16] = { 0x7c, 0x43, 0x61, 0x10, 0xab, 0x2a, 0x4b, 0xbb,
			    0xa8, 0x80, 0xfe, 0x41, 0x99, 0x5c, 0x9f, 0x82 };

void put32(u8 *p, u32 v)
{
	for (int i = 0; i < 4; i++)
		p[i] = (u8)(v >> (8 * i));
}

struct bank {
	u8 b[nvramBankSize];
	u32 off = 24;

	explicit bank(u32 gen)
	{
		memset(b, 0xff, sizeof(b));
		memcpy(b, "3VVN", 4);
		put32(b + 4, nvramBankSize);
		put32(b + 8, gen);
		b[12] = 0xfe;
		b[13] = 0;
		b[14] = 1;
		b[15] = 0;
		put32(b + 16, 0x3000);
		put32(b + 20, 0xd000);
	}

	void add(const char *name, const char *value, bool system,
		 u8 state = 0x7f, u32 attrs = 0)
	{
		u32 n = (u32)strlen(name) + 1, d = (u32)strlen(value);
		u8 *h = b + off;
		memset(h, 0, 36);
		h[0] = 0xaa;
		h[1] = 0x55;
		h[2] = state;
		put32(h + 4, attrs);
		put32(h + 8, n);
		put32(h + 12, d);
		memcpy(h + 16, system ? systemGuid : commonGuid, 16);
		put32(h + 32, crc32Ieee((const u8 *)value, d));
		memcpy(h + 36, name, n);
		memcpy(h + 36 + n, value, d);
		off += 36 + n + d;
	}
};

bool varIs(const struct nvramBank &b, const char *name, bool system,
	   const char *value)
{
	struct nvramVar v;
	return nvramFind(b, name, system, v) == NvramStatus::ok &&
	       v.dataLen == strlen(value) && !memcmp(v.data, value, v.dataLen);
}

/* Applies a plan like the flash does. */
void program(u8 *bank, const struct nvramPlan &p)
{
	for (u32 i = 0; i < p.count; i++)
		for (u32 k = 0; k < p.w[i].len; k++)
			bank[p.w[i].offset + k] &= p.w[i].bytes[k];
}

const char bootVolume[] = "EF57347C-0000-AA11-AA11-00306543ECAC:"
			  "11111111-2222-3333-4444-555555555555:"
			  "AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE";
const char next1[] = "EF57347C-0000-AA11-AA11-00306543ECAC:"
		     "11111111-2222-3333-4444-555555555555:"
		     "99999999-8888-7777-6666-555555555555";
const char next2[] = "EF57347C-0000-AA11-AA11-00306543ECAC:"
		     "11111111-2222-3333-4444-555555555555:"
		     "12345678-9ABC-DEF0-1234-56789ABCDEF0";

void setAndCheck(bank &bk, const char *value, const char *label)
{
	static u8 scratch[nvramBankSize];
	struct nvramBank b;
	check(nvramParse(bk.b, b) == NvramStatus::ok, label);
	static struct nvramPlan plan;
	NvramStatus st = nvramPlanSet(b, "alt-boot-volume", true,
				      (const u8 *)value, (u32)strlen(value), 0,
				      plan);
	check(st == NvramStatus::ok, "  plan");
	st = nvramCheckPlan(bk.b, plan, "alt-boot-volume", true,
			    (const u8 *)value, (u32)strlen(value), scratch);
	check(st == NvramStatus::ok, "  plan check");
	u32 countBefore = b.count;
	program(bk.b, plan);
	check(nvramParse(bk.b, b) == NvramStatus::ok, "  parses after");
	check(varIs(b, "alt-boot-volume", true, value), "  new value reads back");
	check(varIs(b, "boot-volume", true, bootVolume), "  boot-volume unchanged");
	check(varIs(b, "auto-boot", false, "true"), "  common variable unchanged");
	check(b.count == countBefore + 1, "  one variable appended");
}

} // namespace

int main(int argc, char **argv)
{
	check(crc32Ieee((const u8 *)"123456789", 9) == 0xcbf43926,
	      "crc32 check value");

	static bank bk(7);
	bk.add("boot-volume", bootVolume, true, 0x7f, 0);
	bk.add("auto-boot", "true", false);
	bk.add("old-thing", "gone", true, 0x7c);

	u32 gen = 0;
	check(nvramBankGeneration(bk.b, &gen) && gen == 7, "generation");
	struct nvramBank b;
	check(nvramParse(bk.b, b) == NvramStatus::ok && b.count == 3,
	      "parse: 3 variables");
	check(varIs(b, "boot-volume", true, bootVolume), "boot-volume found");
	struct nvramVar v;
	check(nvramFind(b, "old-thing", true, v) == NvramStatus::empty,
	      "deleted variable ignored");
	check(nvramFind(b, "boot-volume", false, v) == NvramStatus::empty,
	      "system and common kept apart");

	setAndCheck(bk, next1, "set alt-boot-volume (new)");
	setAndCheck(bk, next2, "set alt-boot-volume (replace)");
	nvramParse(bk.b, b);
	u32 copies = 0, deleted = 0;
	struct ctx {
		u32 *copies;
	} c = { &copies };
	nvramForEach(
		b,
		[](const struct nvramVar &v, void *p) {
			if (v.nameLen == 15 && !memcmp(v.name, "alt-boot-volume", 15))
				(*static_cast<struct ctx *>(p)->copies)++;
			return true;
		},
		&c);
	for (u32 off = 24; off < b.used;) {
		u32 n, d;
		memcpy(&n, bk.b + off + 8, 4);
		memcpy(&d, bk.b + off + 12, 4);
		if (bk.b[off + 2] == 0x7c && !memcmp(bk.b + off + 36, "alt-", 4))
			deleted++;
		off += 36 + n + d;
	}
	check(copies == 1 && deleted == 1, "old copy marked deleted (0x7c)");

	/* The bank after both writes, then an erased one: an NVRAM image
	 * for asahi-nvram (-d file) to read. */
	if (argc > 1) {
		FILE *f = fopen(argv[1], "wb");
		static u8 ff[nvramBankSize];
		memset(ff, 0xff, sizeof(ff));
		check(f && fwrite(bk.b, 1, sizeof(bk.b), f) == sizeof(bk.b) &&
			      fwrite(ff, 1, sizeof(ff), f) == sizeof(ff) &&
			      !fclose(f),
		      "image written");
	}

	/* Two active copies: refuse. */
	static bank dup(3);
	dup.add("alt-boot-volume", next1, true);
	dup.add("alt-boot-volume", next2, true);
	nvramParse(dup.b, b);
	static struct nvramPlan plan;
	check(nvramPlanSet(b, "alt-boot-volume", true, (const u8 *)next1,
			   (u32)strlen(next1), 0, plan) == NvramStatus::ambiguous,
	      "duplicate refused");

	/* A bad CRC: refuse to parse. */
	static bank bad(3);
	bad.add("boot-volume", bootVolume, true);
	bad.b[24 + 32] ^= 1;
	check(nvramParse(bad.b, b) == NvramStatus::badVar, "bad CRC refused");

	/* A full bank: no room. */
	static bank full(3);
	full.add("boot-volume", bootVolume, true);
	nvramParse(full.b, b);
	memset(full.b + full.off, 0, nvramBankSize - full.off - 40);
	nvramParse(full.b, b);
	check(nvramPlanSet(b, "alt-boot-volume", true, (const u8 *)next1,
			   (u32)strlen(next1), 0, plan) == NvramStatus::noSpace,
	      "full bank refused");

	/* An erased bank. */
	static u8 erased[nvramBankSize];
	memset(erased, 0xff, sizeof(erased));
	check(nvramParse(erased, b) == NvramStatus::empty, "erased bank");

	printf("%s\n", gFails ? "FAILED" : "all passed");
	return gFails ? 1 : 0;
}
