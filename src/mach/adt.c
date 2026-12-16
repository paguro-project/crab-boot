// SPDX-License-Identifier: GPL-2.0
/*
 * Read-only Apple Device Tree walker. Every access is bounds-checked
 * against the size reported in boot_args, since a parsing bug this early
 * would otherwise just hang with a black screen.
 */

#include "adt.h"
#include "string.h"

#define ADT_MAX_DEPTH 32

static bool in_bounds(const struct adt *adt, const void *p, u64 len)
{
	u64 off = (const u8 *)p - adt->base;

	return (const u8 *)p >= adt->base && off <= adt->size &&
	       len <= adt->size - off;
}

bool adt_init(struct adt *adt, const void *base, u32 size)
{
	adt->base = base;
	adt->size = size;
	return base && ((uintptr_t)base & 3) == 0 &&
	       in_bounds(adt, base, sizeof(struct adt_node_hdr));
}

const struct adt_node_hdr *adt_root(const struct adt *adt)
{
	return (const struct adt_node_hdr *)adt->base;
}

static const struct adt_prop *next_prop(const struct adt *adt,
					const struct adt_prop *p)
{
	u64 len = sizeof(*p) + ALIGN_UP((u64)p->length, 4);

	if (!in_bounds(adt, p, len))
		return NULL;
	return (const struct adt_prop *)((const u8 *)p + len);
}

/* Returns a pointer just past the node's properties, or NULL if malformed. */
static const u8 *skip_props(const struct adt *adt,
			    const struct adt_node_hdr *node)
{
	if (!in_bounds(adt, node, sizeof(*node)))
		return NULL;

	const struct adt_prop *p = (const struct adt_prop *)(node + 1);
	for (u32 i = 0; i < node->nprops; i++) {
		if (!in_bounds(adt, p, sizeof(*p)))
			return NULL;
		p = next_prop(adt, p);
		if (!p)
			return NULL;
	}
	return (const u8 *)p;
}

/* Returns a pointer just past the whole subtree, or NULL if malformed. */
static const u8 *skip_node(const struct adt *adt,
			   const struct adt_node_hdr *node, int depth)
{
	if (depth > ADT_MAX_DEPTH)
		return NULL;

	const u8 *p = skip_props(adt, node);
	for (u32 i = 0; p && i < node->nchildren; i++)
		p = skip_node(adt, (const struct adt_node_hdr *)p, depth + 1);
	return p;
}

bool adt_for_each_prop(const struct adt *adt, const struct adt_node_hdr *node,
		       adt_prop_cb cb, void *ctx)
{
	if (!in_bounds(adt, node, sizeof(*node)))
		return false;

	const struct adt_prop *p = (const struct adt_prop *)(node + 1);
	for (u32 i = 0; i < node->nprops; i++) {
		if (!in_bounds(adt, p, sizeof(*p)) ||
		    !in_bounds(adt, p->value, p->length))
			return false;
		if (!cb(p, ctx))
			return true;
		p = next_prop(adt, p);
		if (!p)
			return false;
	}
	return true;
}

bool adt_for_each_child(const struct adt *adt, const struct adt_node_hdr *node,
			adt_node_cb cb, void *ctx)
{
	const u8 *p = skip_props(adt, node);

	for (u32 i = 0; p && i < node->nchildren; i++) {
		const struct adt_node_hdr *child = (const void *)p;
		if (!cb(child, ctx))
			return true;
		p = skip_node(adt, child, 1);
	}
	return p != NULL;
}

struct find_ctx {
	const char *name;
	const struct adt_prop *found;
};

static bool find_cb(const struct adt_prop *p, void *ctx)
{
	struct find_ctx *f = ctx;

	if (strnlen(p->name, ADT_PROP_NAME_LEN) < ADT_PROP_NAME_LEN &&
	    !strcmp(p->name, f->name)) {
		f->found = p;
		return false;
	}
	return true;
}

const struct adt_prop *adt_get_prop(const struct adt *adt,
				    const struct adt_node_hdr *node,
				    const char *name)
{
	struct find_ctx f = { name, NULL };

	adt_for_each_prop(adt, node, find_cb, &f);
	return f.found;
}
