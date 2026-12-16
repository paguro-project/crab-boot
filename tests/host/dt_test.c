// SPDX-License-Identifier: GPL-2.0
/*
 * Host test for src/dt.c: applies the loader fix-ups to a real
 * t8103-j313.dtb with the values seen on the MacBook Air M1 and writes the
 * result, to be decompiled and checked with dtc (see run.sh).
 *
 * Usage: dt_test in.dtb out.dtb
 */

#include <stdio.h>
#include <stdlib.h>

#include "dt.h"
#include "libfdt.h"

int main(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr, "usage: %s in.dtb out.dtb\n", argv[0]);
		return 2;
	}

	FILE *f = fopen(argv[1], "rb");
	if (!f) {
		perror(argv[1]);
		return 1;
	}
	static char in[2 << 20], out[2 << 20];
	size_t n = fread(in, 1, sizeof(in), f);
	fclose(f);

	int r = fdt_open_into(in, out, (int)n + 0x10000);
	if (r < 0) {
		fprintf(stderr, "fdt_open_into: %s\n", fdt_strerror(r));
		return 1;
	}

	/* Values from the M1 (boot_args photo, 2026-12-16). */
	struct dt_params p = {
		.mem_base = 0x8022bc000ull,
		.mem_size = 0x1dd350000ull,
		.rsv_base = 0x8022bc000ull,
		.rsv_size = 0x80e000000ull - 0x8022bc000ull,
		.initrd_start = 0x812200000ull,
		.initrd_end = 0x812300000ull,
		.bootargs = "console=tty0 maxcpus=1",
		.fb_base = 0x9e260c000ull,
		.fb_size = 10240ull * 1600,
		.fb_width = 2560,
		.fb_height = 1600,
		.fb_stride = 10240,
		.fb_format = "x2r10g10b10",
	};
	const char *where;
	r = dt_prepare(out, &p, &where);
	if (r < 0) {
		fprintf(stderr, "dt_prepare: %s: %s\n", where, fdt_strerror(r));
		return 1;
	}
	fdt_pack(out);

	f = fopen(argv[2], "wb");
	fwrite(out, 1, fdt_totalsize(out), f);
	fclose(f);
	return 0;
}
