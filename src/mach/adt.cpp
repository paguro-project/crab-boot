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

struct phandleCtx {
	const struct adt *adt;
	u32 phandle;
	const struct adtNodeHdr *found;
};

static bool phandleCb(const struct adtNodeHdr *node, void *ctx)
{
	auto *f = static_cast<struct phandleCtx *>(ctx);

	if (adtGetU32(f->adt, node, "AAPL,phandle", 0) == f->phandle) {
		f->found = node;
		return false;
	}
	return adtForEachChild(f->adt, node, phandleCb, ctx);
}

const struct adtNodeHdr *adtFindByPhandle(const struct adt *adt,
					  u32 phandle)
{
	if (!phandle)
		return nullptr;
	struct phandleCtx f = { adt, phandle, nullptr };

	adtForEachChild(adt, adtRoot(adt), phandleCb, &f);
	return f.found;
}

u32 adtGetU32(const struct adt *adt, const struct adtNodeHdr *node,
	      const char *name, u32 dflt)
{
	if (!node)
		return dflt;
	const struct adtProp *p = adtGetProp(adt, node, name);

	if (!p || p->length < 4)
		return dflt;
	return (u32)p->value[0] | ((u32)p->value[1] << 8) |
	       ((u32)p->value[2] << 16) | ((u32)p->value[3] << 24);
}

struct parentCtx {
	const struct adt *adt;
	const struct adtNodeHdr *node; /* the node whose children we walk */
	const struct adtNodeHdr *target;
	const struct adtNodeHdr **out;
};

/* Records `c->node` as the parent of `target` when it is found in the
 * subtree being walked; `node` becomes the walked node on recursion. */
static bool parentHit(const struct adtNodeHdr *child, void *p)
{
	auto *c = static_cast<struct parentCtx *>(p);

	if (child == c->target) {
		*c->out = c->node;
		return false;
	}
	struct parentCtx sub = { c->adt, child, c->target, c->out };

	return adtForEachChild(c->adt, child, parentHit, &sub);
}

const struct adtNodeHdr *adtParent(const struct adt *adt,
				   const struct adtNodeHdr *node)
{
	if (node == adtRoot(adt))
		return nullptr;

	const struct adtNodeHdr *parent = nullptr;
	struct parentCtx c = { adt, adtRoot(adt), node, &parent };

	adtForEachChild(adt, adtRoot(adt), parentHit, &c);
	return parent;
}

/* Little-endian 32-bit cell `index`, 0 when the property is too short. */
static u64 regCellLe(const struct adtProp *reg, u32 index)
{
	u64 v = 0;

	if (!reg || reg->length < (index + 1) * 4)
		return 0;
	for (u32 i = 0; i < 4; i++)
		v |= (u64)reg->value[index * 4 + i] << (i * 8);
	return v;
}

/*
 * reg entry `index` as a little-endian address of `cells` cells: the
 * first cell is the low word, so walk the entry backwards. Entries are
 * address + size, so the stride is `cells + sizeCells` (missing the size
 * cells made every index above 0 read the wrong words).
 */
static u64 regAddrLe(const struct adtProp *reg, u32 cells, u32 sizeCells,
		     u32 index)
{
	u64 v = 0;

	if (!reg)
		return 0;
	for (u32 i = cells; i-- > 0;) {
		u32 c = index * (cells + sizeCells) + i;

		if (reg->length < (c + 1) * 4)
			continue; /* short property: skip the missing cell */
		v = (v << 32) | regCellLe(reg, c);
	}
	return v;
}

/* Value of a u32 property, or `dflt` when absent (node may be null). */
static u32 propU32(const struct adt *adt, const struct adtNodeHdr *node,
		   const char *name, u32 dflt)
{
	if (!node)
		return dflt;
	const struct adtProp *p = adtGetProp(adt, node, name);

	if (!p || p->length < 4)
		return dflt;
	u32 v = 0;

	for (u32 i = 0; i < 4; i++)
		v |= (u32)p->value[i] << (i * 8);
	return v;
}

/*
 * Translates one address from `node`'s address space into `parent`'s via
 * the parent's `ranges`: child-addr (#address-cells of the parent),
 * parent-addr (#address-cells of the grandparent), size (#size-cells of
 * the parent). False when there is no ranges or no matching entry.
 */
static bool rangesTranslate(const struct adt *adt,
			    const struct adtNodeHdr *parent, u64 addr,
			    u64 *out)
{
	const struct adtProp *ranges = adtGetProp(adt, parent, "ranges");

	if (!ranges)
		return false;

	u32 aCells = propU32(adt, parent, "#address-cells", 2);
	u32 pCells =
		propU32(adt, adtParent(adt, parent), "#address-cells", 2);
	u32 sCells = propU32(adt, parent, "#size-cells", 1);
	u32 entry = aCells + pCells + sCells;

	for (u64 off = 0; off + entry * 4 <= ranges->length;
	     off += entry * 4) {
		u32 o = (u32)(off / 4);
		u64 child = 0, parentAddr = 0, size = 0;

		/* First cell is the low word: walk each field backwards. */
		for (u32 i = aCells; i-- > 0;)
			child = (child << 32) | regCellLe(ranges, o + i);
		for (u32 i = pCells; i-- > 0;)
			parentAddr = (parentAddr << 32) |
				     regCellLe(ranges, o + aCells + i);
		for (u32 i = sCells; i-- > 0;)
			size = (size << 32) |
			       regCellLe(ranges, o + aCells + pCells + i);

		if (child > addr || addr - child >= size)
			continue;
		*out = parentAddr + (addr - child);
		return true;
	}
	return false;
}

u64 adtRegPa(const struct adt *adt, const struct adtNodeHdr *node,
	     const struct adtNodeHdr *parent, u32 index)
{
	u64 addr =
		regAddrLe(adtGetProp(adt, node, "reg"),
			  propU32(adt, parent, "#address-cells", 2),
			  propU32(adt, parent, "#size-cells", 2), index);

	if (!addr)
		return 0;

	while (parent) {
		u64 translated = 0;

		if (!rangesTranslate(adt, parent, addr, &translated))
			break; /* no matching range: keep the current value */
		addr = translated;
		parent = adtParent(adt, parent);
	}
	return addr;
}

bool adtRegRaw(const struct adt *adt, const struct adtNodeHdr *node,
	       const struct adtNodeHdr *parent, u32 index, u64 *addr,
	       u64 *size)
{
	const struct adtProp *reg = adtGetProp(adt, node, "reg");
	u32 aCells = propU32(adt, parent, "#address-cells", 2);
	u32 sCells = propU32(adt, parent, "#size-cells", 2);
	u32 entry = aCells + sCells;

	if (!reg || aCells > 2 || sCells > 2 ||
	    reg->length < (index + 1) * entry * 4)
		return false;
	u64 a = 0, s = 0;
	for (u32 i = aCells; i-- > 0;)
		a = (a << 32) | regCellLe(reg, index * entry + i);
	for (u32 i = sCells; i-- > 0;)
		s = (s << 32) | regCellLe(reg, index * entry + aCells + i);
	*addr = a;
	*size = s;
	return true;
}
