// SPDX-License-Identifier: GPL-2.0
/*
 * Device tree fix-ups for Linux on the t8103.
 *
 * The mainline device trees (arch/arm64/boot/dts/apple/t8103-jxxx.dtsi)
 * leave these to the loader:
 *   /memory@800000000           reg = <0x8 0 0x2 0>; "To be filled by loader"
 *   /chosen/framebuffer@0       reg = <0 0 0 0>, format properties, disabled
 *   /cpus/cpu@N                 cpu-release-addr = <0 0> (spin-table, M3)
 * The framebuffer format names come from the simple-framebuffer binding
 * (Documentation/devicetree/bindings/display/simple-framebuffer.yaml).
 * Both / and /chosen use #address-cells = <2> and #size-cells = <2>.
 */

#include "dt.h"

/* libfdt is vendored C: C++ linkage must match its unmangled symbols. */
extern "C" {
#include "libfdt/libfdt.h"
}

static int setReg(void *fdt, int node, u64 base, u64 size)
{
	fdt64_t reg[2] = { cpu_to_fdt64(base), cpu_to_fdt64(size) };

	return fdt_setprop(fdt, node, "reg", reg, sizeof(reg));
}

static int findMemoryNode(void *fdt)
{
	int node = fdt_path_offset(fdt, "/memory@800000000");

	if (node >= 0)
		return node;
	/* Fall back to any node with deviceType = "memory". */
	return fdt_node_offset_by_prop_value(fdt, -1, "device_type", "memory",
					     sizeof("memory"));
}

int dtPrepare(void *fdt, const struct dtParams *p, const char **where)
{
	int node;
	int r;

	*where = "memory node";
	node = findMemoryNode(fdt);
	if (node < 0)
		return node;

	*where = "memory reg";
	r = setReg(fdt, node, p->memBase, p->memSize);
	if (r < 0)
		return r;

	if (p->rsvSize) {
		*where = "memory reservation";
		r = fdt_add_mem_rsv(fdt, p->rsvBase, p->rsvSize);
		if (r < 0)
			return r;
	}

	*where = "/chosen";
	node = fdt_path_offset(fdt, "/chosen");
	if (node < 0)
		return node;

	if (p->bootargs) {
		*where = "bootargs";
		r = fdt_setprop_string(fdt, node, "bootargs", p->bootargs);
		if (r < 0)
			return r;
	}
	if (p->initrdEnd > p->initrdStart) {
		*where = "initrd start";
		r = fdt_setprop_u64(fdt, node, "linux,initrd-start",
				    p->initrdStart);
		if (r < 0)
			return r;
		*where = "initrd end";
		r = fdt_setprop_u64(fdt, node, "linux,initrd-end",
				    p->initrdEnd);
		if (r < 0)
			return r;
	}

	/* A device tree without the node (QEMU virt) gets no framebuffer. */
	node = p->fbBase && p->fbSize
		       ? fdt_path_offset(fdt, "/chosen/framebuffer@0")
		       : -FDT_ERR_NOTFOUND;
	if (node >= 0) {
		*where = "framebuffer reg";
		r = setReg(fdt, node, p->fbBase, p->fbSize);
		if (r < 0)
			return r;
		*where = "framebuffer width";
		r = fdt_setprop_u32(fdt, node, "width", p->fbWidth);
		if (r < 0)
			return r;
		*where = "framebuffer height";
		r = fdt_setprop_u32(fdt, node, "height", p->fbHeight);
		if (r < 0)
			return r;
		*where = "framebuffer stride";
		r = fdt_setprop_u32(fdt, node, "stride", p->fbStride);
		if (r < 0)
			return r;
		*where = "framebuffer format";
		r = fdt_setprop_string(fdt, node, "format", p->fbFormat);
		if (r < 0)
			return r;
		*where = "framebuffer status";
		r = fdt_setprop_string(fdt, node, "status", "okay");
		if (r < 0)
			return r;
	}

	*where = nullptr;
	return 0;
}
