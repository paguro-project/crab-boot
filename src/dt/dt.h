// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/*
 * Fills in the fields of the Linux device tree (t8103-j313.dtb) that are
 * left "to be filled by loader". Independent of the hardware: the host test
 * (tests/host/dt_test.cpp) runs it on the real .dtb with made-up values.
 */
struct dtParams {
	u64 memBase, memSize;       /* RAM Linux may use */
	u64 rsvBase, rsvSize;       /* inside it, kept for iBoot data and us */
	u64 initrdStart, initrdEnd; /* 0, 0 if none */
	const char *bootargs;
	u64 fbBase, fbSize;         /* 0 if no framebuffer */
	u32 fbWidth, fbHeight, fbStride;
	const char *fbFormat;        /* simple-framebuffer "format" */
};

/*
 * `fdt` must already be open with room to grow (fdt_open_into).
 * Returns 0 or a negative libfdt error; *where names the failing step.
 */
int dtPrepare(void *fdt, const struct dtParams *p, const char **where);

