/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Apple Device Tree (ADT) as passed by iBoot.
 *
 * Binary format, from XNU pexpert/pexpert/device_tree.h and
 * pexpert/gen/device_tree.c (APSL-2.0):
 *
 *   node     := u32 nProperties, u32 nChildren, property[nProperties],
 *               node[nChildren]
 *   property := char name[32] (NUL terminated), u32 length,
 *               u8 value[length], padded to a multiple of 4 bytes
 */
#ifndef CRAB_ADT_H
#define CRAB_ADT_H

#include "types.h"

#define ADT_PROP_NAME_LEN 32

struct adt_node_hdr {
	u32 nprops;
	u32 nchildren;
};

struct adt_prop {
	char name[ADT_PROP_NAME_LEN];
	u32 length;
	u8 value[];
};

struct adt {
	const u8 *base;
	u32 size;
};

typedef bool (*adt_prop_cb)(const struct adt_prop *prop, void *ctx);
typedef bool (*adt_node_cb)(const struct adt_node_hdr *node, void *ctx);

/* Returns false if the ADT root is out of bounds. */
bool adt_init(struct adt *adt, const void *base, u32 size);
const struct adt_node_hdr *adt_root(const struct adt *adt);

/* Iteration stops early when the callback returns false. */
bool adt_for_each_prop(const struct adt *adt, const struct adt_node_hdr *node,
		       adt_prop_cb cb, void *ctx);
bool adt_for_each_child(const struct adt *adt, const struct adt_node_hdr *node,
			adt_node_cb cb, void *ctx);

const struct adt_prop *adt_get_prop(const struct adt *adt,
				    const struct adt_node_hdr *node,
				    const char *name);

/* Recursive search: first node whose "name" property equals `name`. */
const struct adt_node_hdr *adt_find_by_name(const struct adt *adt,
					    const char *name);

/* Recursive search: first node whose "compatible" contains `needle`. */
const struct adt_node_hdr *adt_find_by_compat(const struct adt *adt,
					      const char *needle);

/* Big-endian reg cell `index` of `node`, 0 when absent. */
u64 adt_reg_cell(const struct adt *adt, const struct adt_node_hdr *node,
		 u32 index);

#endif
