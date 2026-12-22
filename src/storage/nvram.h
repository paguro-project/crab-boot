// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/*
 * Apple NVRAM, format v3 (the one Apple Silicon uses), after asahi-nvram
 * apple-nvram/src/v3.rs, itself after XNU's IONVRAMV3Handler.cpp.
 *
 * The NVRAM partition is a row of 64 KiB banks. A bank in use starts
 * with a 24-byte store header ("3VVN", size, generation, state, flags,
 * version 1, the size limits of the system and common variables); the
 * bank with the highest generation is the active one. Variables follow
 * the header back to back: a 36-byte header (0x55AA, state, attributes,
 * name size with its NUL, data size, a 16-byte GUID telling system from
 * common variables, CRC-32 of the data), the name, its NUL, the data.
 * Only variables in state 0x7F (added) count.
 *
 * Nothing is ever rewritten in place: a new value is appended after the
 * last variable, in flash still erased to 0xFF, and the old one is
 * marked deleted by clearing bits of its state byte (0x7F -> 0x7E "in
 * deleted transition" -> 0x7C deleted, the EDK2 variable store order:
 * at every step one valid copy exists). NOR flash can clear bits
 * without an erase, so no sector is ever erased.
 *
 * This module only reads a copy of one bank and plans the writes; the
 * caller programs them (spiNor.h). Host-testable: no hardware access.
 */

constexpr u32 nvramBankSize = 0x10000;
constexpr u32 nvramMaxWrites = 3;
constexpr u32 nvramMaxVarBytes = 256; /* what crab-boot ever writes */

enum class NvramStatus : u8 {
	ok,
	empty,      /* the bank is erased (all 0xFF) */
	notV3,      /* no "3VVN" version 1 header */
	badHeader,  /* sizes in the store header make no sense */
	badVar,     /* a variable header, size or CRC is wrong */
	ambiguous,  /* the same variable is valid twice */
	noSpace,    /* the bank or the variable kind is full */
	unsupported /* a request crab-boot does not make */
};

const char *nvramStatusName(NvramStatus s);

struct nvramBank {
	const u8 *data;   /* the bank, nvramBankSize bytes */
	u32 size;         /* store size from the header */
	u32 generation;
	u8 state, flags;
	u32 systemSize, commonSize;
	u32 used;         /* header + every variable, deleted ones too */
	u32 usableEnd;    /* end of the erased area after the variables */
	u32 systemUsed, commonUsed; /* active variables only */
	u32 count;        /* variables, deleted ones too */
};

struct nvramVar {
	u32 offset;  /* of its header in the bank */
	u32 size;    /* header + name + NUL + data */
	u8 state;
	u32 attrs;
	bool system;
	const u8 *name;
	u32 nameLen; /* without the NUL */
	const u8 *data;
	u32 dataLen;
};

/* The 24-byte header of a bank: its generation, or false when the bank
 * is erased or not v3. */
bool nvramBankGeneration(const u8 *hdr, u32 *generation);

/* Parses a whole bank (nvramBankSize bytes), checking every variable's
 * header, bounds and CRC. */
NvramStatus nvramParse(const u8 *bank, struct nvramBank &out);

/* Calls `cb` for each active variable; stops when it returns false. */
using nvramVarFn = bool (*)(const struct nvramVar &v, void *ctx);
void nvramForEach(const struct nvramBank &b, nvramVarFn cb, void *ctx);

/* The active instance of `name` (system or common). ok, empty (none) or
 * ambiguous (two active copies). */
NvramStatus nvramFind(const struct nvramBank &b, const char *name,
		      bool system, struct nvramVar &out);

/* One flash write: `len` bytes at `offset` in the bank. */
struct nvramWrite {
	u32 offset;
	u32 len;
	u8 bytes[36 + 64 + nvramMaxVarBytes];
};

struct nvramPlan {
	struct nvramWrite w[nvramMaxWrites];
	u32 count;
	u32 newOffset; /* where the new copy goes */
};

/*
 * Plans setting system or common variable `name` to `data`: the old
 * copy (if any) to "in deleted transition", the new copy appended, the
 * old copy to deleted. The new copy keeps the old one's attributes, or
 * takes `attrs` when there is none. Checks the bank has the room the
 * store header allows.
 */
NvramStatus nvramPlanSet(const struct nvramBank &b, const char *name,
			 bool system, const u8 *data, u32 len, u32 attrs,
			 struct nvramPlan &out);

/*
 * Applies `plan` to a RAM copy of the bank the way NOR flash does
 * (bit-wise AND) and checks the result: every write only clears bits,
 * the bank parses again, `name` reads back as `data` and every other
 * active variable is unchanged. The last line of defence before the
 * flash is touched.
 */
NvramStatus nvramCheckPlan(const u8 *bank, const struct nvramPlan &plan,
			   const char *name, bool system, const u8 *data,
			   u32 len, u8 *scratch);
