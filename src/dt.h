/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CRAB_DT_H
#define CRAB_DT_H

#include "types.h"

/*
 * Fills in the fields of the Linux device tree (t8103-j313.dtb) that are
 * left "to be filled by loader". Independent of the hardware: the host test
 * (tests/host/dt_test.c) runs it on the real .dtb with made-up values.
 */
struct dt_params {
	u64 mem_base, mem_size;       /* RAM Linux may use */
	u64 rsv_base, rsv_size;       /* inside it, kept for iBoot data and us */
	u64 initrd_start, initrd_end; /* 0, 0 if none */
	const char *bootargs;
	u64 fb_base, fb_size;         /* 0 if no framebuffer */
	u32 fb_width, fb_height, fb_stride;
	const char *fb_format;        /* simple-framebuffer "format" */
};

/*
 * `fdt` must already be open with room to grow (fdt_open_into).
 * Returns 0 or a negative libfdt error; *where names the failing step.
 */
int dt_prepare(void *fdt, const struct dt_params *p, const char **where);

#endif
