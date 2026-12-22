// SPDX-License-Identifier: GPL-2.0
/*
 * Apple Device Tree (ADT) as passed by iBoot.
 *
 * Binary format, from XNU pexpert/pexpert/deviceTree.h and
 * pexpert/gen/deviceTree.c (APSL-2.0):
 *
 *   node     := u32 nProperties, u32 nChildren, property[nProperties],
 *               node[nChildren]
 *   property := char name[32] (NUL terminated), u32 length,
 *               u8 value[length], padded to a multiple of 4 bytes
 */
#pragma once

#include "types.h"

constexpr u32 adtPropNameLen = 32;

struct adtNodeHdr {
	u32 nprops;
	u32 nchildren;
};

struct adtProp {
	char name[adtPropNameLen];
	u32 length;
	u8 value[];
};

struct adt {
	const u8 *base;
	u32 size;
};

using adtPropCb = bool (*)(const struct adtProp *prop, void *ctx);
using adtNodeCb = bool (*)(const struct adtNodeHdr *node, void *ctx);

/* Returns false if the ADT root is out of bounds. */
bool adtInit(struct adt *adt, const void *base, u32 size);
const struct adtNodeHdr *adtRoot(const struct adt *adt);

/* Iteration stops early when the callback returns false. */
bool adtForEachProp(const struct adt *adt, const struct adtNodeHdr *node,
		    adtPropCb cb, void *ctx);
bool adtForEachChild(const struct adt *adt, const struct adtNodeHdr *node,
		     adtNodeCb cb, void *ctx);

const struct adtProp *adtGetProp(const struct adt *adt,
				 const struct adtNodeHdr *node,
				 const char *name);

/* Recursive search: first node whose "name" property equals `name`. */
const struct adtNodeHdr *adtFindByName(const struct adt *adt,
				       const char *name);

/* Recursive search: first node whose "compatible" contains `needle`. */
const struct adtNodeHdr *adtFindByCompat(const struct adt *adt,
					 const char *needle);

/*
 * Recursive search: the node whose "AAPL,phandle" equals `phandle`, the
 * handle other nodes use to reference it (e.g. the controller named by a
 * "function-*" property). nullptr when absent.
 */
const struct adtNodeHdr *adtFindByPhandle(const struct adt *adt,
					  u32 phandle);

/* Little-endian u32 property, or `dflt` when absent or too short. */
u32 adtGetU32(const struct adt *adt, const struct adtNodeHdr *node,
	      const char *name, u32 dflt);

/* Parent of `node` (nullptr for the root or a malformed node). */
const struct adtNodeHdr *adtParent(const struct adt *adt,
				   const struct adtNodeHdr *node);

/*
 * Physical address of reg entry `index` of `node`: little-endian 32-bit
 * cells, each entry the parent's #address-cells (default 2, as on Apple
 * Silicon) followed by its #size-cells (default 2), translated through
 * the parent's `ranges` (walked up to the root). 0 when absent.
 */
u64 adtRegPa(const struct adt *adt, const struct adtNodeHdr *node,
	     const struct adtNodeHdr *parent, u32 index);
/*
 * reg entry `index` of `node` as stored, without the `ranges`
 * translation: the address (parent's #address-cells, default 2) and the
 * size (its #size-cells, default 2). False when the entry is missing.
 * For nodes whose reg is an offset inside a device (a flash partition).
 */
bool adtRegRaw(const struct adt *adt, const struct adtNodeHdr *node,
	       const struct adtNodeHdr *parent, u32 index, u64 *addr,
	       u64 *size);
