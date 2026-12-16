// SPDX-License-Identifier: GPL-2.0
/*
 * Read-only Apple Device Tree walker. Every access is bounds-checked
 * against the size reported in bootArgs, since a parsing bug this early
 * would otherwise just hang with a black screen.
 */

#include "adt.h"
#include "string.h"

constexpr u32 adtMaxDepth = 32;

static bool inBounds(const struct adt *adt, const void *p, u64 len)
{
	u64 off = (const u8 *)p - adt->base;

	return (const u8 *)p >= adt->base && off <= adt->size &&
	       len <= adt->size - off;
}

bool adtInit(struct adt *adt, const void *base, u32 size)
{
	adt->base = static_cast<const u8 *>(base);
	adt->size = size;
	return base && ((uintptrT)base & 3) == 0 &&
	       inBounds(adt, base, sizeof(struct adtNodeHdr));
}

const struct adtNodeHdr *adtRoot(const struct adt *adt)
{
	return (const struct adtNodeHdr *)adt->base;
}

static const struct adtProp *nextProp(const struct adt *adt,
					const struct adtProp *p)
{
	u64 len = sizeof(*p) + alignUp((u64)p->length, 4);

	if (!inBounds(adt, p, len))
		return nullptr;
	return (const struct adtProp *)((const u8 *)p + len);
}

/* Returns a pointer just past the node's properties, or nullptr if malformed. */
static const u8 *skipProps(const struct adt *adt,
			    const struct adtNodeHdr *node)
{
	if (!inBounds(adt, node, sizeof(*node)))
		return nullptr;

	const struct adtProp *p = (const struct adtProp *)(node + 1);
	for (u32 i = 0; i < node->nprops; i++) {
		if (!inBounds(adt, p, sizeof(*p)))
			return nullptr;
		p = nextProp(adt, p);
		if (!p)
			return nullptr;
	}
	return (const u8 *)p;
}

/* Returns a pointer just past the whole subtree, or nullptr if malformed. */
	const u8 *skipNode(const struct adt *adt,
			   const struct adtNodeHdr *node, u32 depth)
{
	if (depth > adtMaxDepth)
		return nullptr;

	const u8 *p = skipProps(adt, node);
	for (u32 i = 0; p && i < node->nchildren; i++)
		p = skipNode(adt, (const struct adtNodeHdr *)p, depth + 1);
	return p;
}

bool adtForEachProp(const struct adt *adt, const struct adtNodeHdr *node,
		       adtPropCb cb, void *ctx)
{
	if (!inBounds(adt, node, sizeof(*node)))
		return false;

	const struct adtProp *p = (const struct adtProp *)(node + 1);
	for (u32 i = 0; i < node->nprops; i++) {
		if (!inBounds(adt, p, sizeof(*p)) ||
		    !inBounds(adt, p->value, p->length))
			return false;
		if (!cb(p, ctx))
			return true;
		p = nextProp(adt, p);
		if (!p)
			return false;
	}
	return true;
}

bool adtForEachChild(const struct adt *adt, const struct adtNodeHdr *node,
			adtNodeCb cb, void *ctx)
{
	const u8 *p = skipProps(adt, node);

	for (u32 i = 0; p && i < node->nchildren; i++) {
		const struct adtNodeHdr *child =
			reinterpret_cast<const struct adtNodeHdr *>(p);
		if (!cb(child, ctx))
			return true;
		p = skipNode(adt, child, 1);
	}
	return p != nullptr;
}

struct findCtx {
	const char *name;
	const struct adtProp *found;
};

static bool findCb(const struct adtProp *p, void *ctx)
{
	struct findCtx *f = static_cast<struct findCtx *>(ctx);

	if (strnlen(p->name, adtPropNameLen) < adtPropNameLen &&
	    !strcmp(p->name, f->name)) {
		f->found = p;
		return false;
	}
	return true;
}

const struct adtProp *adtGetProp(const struct adt *adt,
				    const struct adtNodeHdr *node,
				    const char *name)
{
	struct findCtx f = { name, nullptr };

	adtForEachProp(adt, node, findCb, &f);
	return f.found;
}

struct nodeFindCtx {
	const struct adt *adt;
	const char *needle;
	bool byCompat;
	const struct adtNodeHdr *found;
};

/* True if the property value is exactly the NUL-terminated `s`. */
static bool propStrEq(const struct adtProp *p, const char *s)
{
	u32 i = 0;

	while (i < p->length && p->value[i] && s[i] &&
	       p->value[i] == (u8)s[i])
		i++;
	return (i == p->length || !p->value[i]) && !s[i];
}

static bool nodeFindCb(const struct adtNodeHdr *node, void *ctx)
{
	struct nodeFindCtx *f = static_cast<struct nodeFindCtx *>(ctx);
	const struct adtProp *p = adtGetProp(f->adt, node,
						f->byCompat ? "compatible"
							       : "name");
	if (p) {
		bool hit = f->byCompat ?
			blobContains(p->value, p->length, f->needle) :
			propStrEq(p, f->needle);
		if (hit) {
			f->found = node;
			return false;
		}
	}
	return adtForEachChild(f->adt, node, nodeFindCb, ctx);
}

static const struct adtNodeHdr *adtFind(const struct adt *adt,
					   const char *needle, bool byCompat)
{
	struct nodeFindCtx f = { adt, needle, byCompat, nullptr };

	adtForEachChild(adt, adtRoot(adt), nodeFindCb, &f);
	return f.found;
}

const struct adtNodeHdr *adtFindByName(const struct adt *adt,
					    const char *name)
{
	return adtFind(adt, name, false);
}

const struct adtNodeHdr *adtFindByCompat(const struct adt *adt,
					      const char *needle)
{
	return adtFind(adt, needle, true);
}

/*
 * First reg value as a big-endian 64-bit cell (the SIO, DART and SPI
 * blocks all use 64-bit cells); 0 when absent or shorter.
 */
u64 adtRegCell(const struct adt *adt, const struct adtNodeHdr *node,
		 u32 index)
{
	const struct adtProp *reg = adtGetProp(adt, node, "reg");
	u64 v = 0;

	if (!reg)
		return 0;
	for (u32 i = 0; i < 8; i++) {
		u32 off = index * 4 + i;
		if (off >= reg->length)
			break;
		v = (v << 8) | reg->value[off];
	}
	return v;
}
