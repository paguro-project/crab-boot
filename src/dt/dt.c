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
#include "libfdt/libfdt.h"

#define TRY(step, expr)                \
	do {                           \
		int _r = (expr);       \
		if (_r < 0) {          \
			*where = step; \
			return _r;     \
		}                      \
	} while (0)

static int set_reg(void *fdt, int node, u64 base, u64 size)
{
	fdt64_t reg[2] = { cpu_to_fdt64(base), cpu_to_fdt64(size) };

	return fdt_setprop(fdt, node, "reg", reg, sizeof(reg));
}

static int find_memory_node(void *fdt)
{
	int node = fdt_path_offset(fdt, "/memory@800000000");

	if (node >= 0)
		return node;
	/* Fall back to any node with device_type = "memory". */
	return fdt_node_offset_by_prop_value(fdt, -1, "device_type", "memory",
					     sizeof("memory"));
}

int dt_prepare(void *fdt, const struct dt_params *p, const char **where)
{
	int node;

	*where = "memory node";
	TRY("memory node", node = find_memory_node(fdt));
	TRY("memory reg", set_reg(fdt, node, p->mem_base, p->mem_size));

	if (p->rsv_size)
		TRY("memory reservation",
		    fdt_add_mem_rsv(fdt, p->rsv_base, p->rsv_size));

	TRY("/chosen", node = fdt_path_offset(fdt, "/chosen"));
	if (p->bootargs)
		TRY("bootargs", fdt_setprop_string(fdt, node, "bootargs",
						   p->bootargs));
	if (p->initrd_end > p->initrd_start) {
		TRY("initrd start", fdt_setprop_u64(fdt, node,
						    "linux,initrd-start",
						    p->initrd_start));
		TRY("initrd end", fdt_setprop_u64(fdt, node, "linux,initrd-end",
						  p->initrd_end));
	}

	if (p->fb_base && p->fb_size) {
		TRY("framebuffer node",
		    node = fdt_path_offset(fdt, "/chosen/framebuffer@0"));
		TRY("framebuffer reg",
		    set_reg(fdt, node, p->fb_base, p->fb_size));
		TRY("framebuffer width",
		    fdt_setprop_u32(fdt, node, "width", p->fb_width));
		TRY("framebuffer height",
		    fdt_setprop_u32(fdt, node, "height", p->fb_height));
		TRY("framebuffer stride",
		    fdt_setprop_u32(fdt, node, "stride", p->fb_stride));
		TRY("framebuffer format",
		    fdt_setprop_string(fdt, node, "format", p->fb_format));
		TRY("framebuffer status",
		    fdt_setprop_string(fdt, node, "status", "okay"));
	}

	*where = NULL;
	return 0;
}
