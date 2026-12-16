// SPDX-License-Identifier: GPL-2.0
/*
 * Stage 1 Linux: place the embedded kernel, device tree and initramfs in
 * RAM and enter the kernel, following Documentation/arch/arm64/booting.rst
 * (mainline Linux):
 *  - Image header: text_offset at 0x08, image_size at 0x10, flags at 0x18,
 *    magic "ARM\x64" (0x644d5241) at 0x38, all little endian;
 *  - the Image goes text_offset bytes above a 2 MiB aligned base;
 *  - the dtb on an 8-byte boundary, at most 2 MiB, not sharing a 2 MiB
 *    region that needs specific attributes (we give it its own);
 *  - entry with x0 = dtb, x1..x3 = 0, DAIF masked, MMU off, and the loaded
 *    ranges cleaned to the PoC with maintenance by VA.
 *
 * RAM is what iBoot reports (boot_args phys_base/mem_size, the range XNU
 * itself uses). Everything below top_of_kernel_data (iBoot's data, the ADT,
 * boot_args and crab-boot with its payload) is reserved for Linux.
 */

#include "dt.h"
#include "libfdt/libfdt.h"
#include "linux.h"
#include "string.h"

#define SZ_2M        0x200000ull
#define DTB_SLACK    0x10000u   /* room for the properties dt.c adds */
#define IMAGE_MAGIC  0x644d5241u

#ifndef CRAB_LINUX
#define CRAB_LINUX 0
#endif

#if CRAB_LINUX
extern const u8 linux_payload[];
extern const u64 linux_payload_layout[6];
#endif

struct image_header {
	u32 code0, code1;
	u64 text_offset;
	u64 image_size;
	u64 flags;
	u64 res2, res3, res4;
	u32 magic;
	u32 res5;
};

bool linux_present(void)
{
	return CRAB_LINUX;
}

/* 8-byte copies: both ends are 16 KiB aligned (payload) or 2 MiB aligned. */
static __attribute__((unused)) void copy64(u64 dst, const void *src, u64 size)
{
	volatile u64 *d = (volatile u64 *)(uintptr_t)dst;
	const volatile u64 *s = src;

	for (u64 i = 0; i < (size + 7) / 8; i++)
		d[i] = s[i];
}

static __attribute__((unused)) void clean_inval_dcache(u64 start, u64 size)
{
	u64 ctr, line;

	__asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
	line = 4ull << ((ctr >> 16) & 0xf); /* CTR_EL0.DminLine, in words */
	for (u64 a = start & ~(line - 1); a < start + size; a += line)
		__asm__ volatile("dc civac, %0" : : "r"(a) : "memory");
	__asm__ volatile("dsb sy" : : : "memory");
}

static __attribute__((unused)) u64 read_le64(const volatile u8 *p)
{
	u64 v = 0;

	for (int i = 7; i >= 0; i--)
		v = v << 8 | p[i];
	return v;
}

bool linux_prepare(const struct boot_args *ba, const char *cmdline,
		   struct linux_layout *l, const char **err)
{
#if !CRAB_LINUX
	(void)ba;
	(void)cmdline;
	(void)l;
	*err = "no Linux payload in this build";
	return false;
#else
	const u8 *kernel = linux_payload + linux_payload_layout[0];
	const u8 *dtb = linux_payload + linux_payload_layout[2];
	const u8 *initrd = linux_payload + linux_payload_layout[4];
	u64 kernel_file = linux_payload_layout[1];
	u64 dtb_file = linux_payload_layout[3];
	u64 initrd_file = linux_payload_layout[5];

	/* Image header (byte loads: the payload is Device memory). */
	const volatile u8 *h = kernel;
	u32 magic = h[0x38] | h[0x39] << 8 | h[0x3a] << 16 | (u32)h[0x3b] << 24;
	if (magic != IMAGE_MAGIC) {
		*err = "kernel Image: bad magic";
		return false;
	}
	u64 text_offset = read_le64(h + 0x08);
	u64 image_size = read_le64(h + 0x10);
	if (!image_size) {
		*err = "kernel Image: no image_size (pre-3.17 kernel)";
		return false;
	}
	if (image_size < kernel_file)
		image_size = kernel_file;

	l->ram_base = ba->phys_base;
	l->ram_end = ba->phys_base + ba->mem_size;
	l->kernel = ALIGN_UP(ba->top_of_kernel_data, SZ_2M) + text_offset;
	l->kernel_size = image_size;
	l->dtb = ALIGN_UP(l->kernel + image_size, SZ_2M);
	l->dtb_size = dtb_file + DTB_SLACK;
	l->initrd = l->dtb + SZ_2M;
	l->initrd_size = initrd_file;
	l->rsv_base = ba->phys_base;
	l->rsv_size = ALIGN_UP(ba->top_of_kernel_data, SZ_2M) - ba->phys_base;

	if (l->dtb_size > SZ_2M) {
		*err = "device tree larger than 2 MiB";
		return false;
	}
	if (l->initrd + l->initrd_size > l->ram_end) {
		*err = "payload does not fit in RAM";
		return false;
	}
	/* iBoot reports top_of_kernel_data above our image; check anyway. */
	if (l->kernel - text_offset < (u64)(uintptr_t)(initrd + initrd_file)) {
		*err = "top_of_kernel_data is inside crab-boot";
		return false;
	}

	copy64(l->kernel, kernel, kernel_file);
	if (initrd_file)
		copy64(l->initrd, initrd, initrd_file);

	void *fdt = (void *)(uintptr_t)l->dtb;
	int r = fdt_open_into(dtb, fdt, (int)l->dtb_size);
	if (r < 0) {
		*err = fdt_strerror(r);
		return false;
	}

	u64 fb_base = ba->video.base & ~3ull;
	u32 depth = (u32)(ba->video.depth & 0xff);
	struct dt_params p = {
		.mem_base = l->ram_base,
		.mem_size = l->ram_end - l->ram_base,
		.rsv_base = l->rsv_base,
		.rsv_size = l->rsv_size,
		.initrd_start = initrd_file ? l->initrd : 0,
		.initrd_end = initrd_file ? l->initrd + initrd_file : 0,
		.bootargs = cmdline,
		.fb_base = fb_base,
		.fb_size = ba->video.row_bytes * ba->video.height,
		.fb_width = (u32)ba->video.width,
		.fb_height = (u32)ba->video.height,
		.fb_stride = (u32)ba->video.row_bytes,
		.fb_format = depth == 30 ? "x2r10g10b10" : "x8r8g8b8",
	};
	const char *where;
	r = dt_prepare(fdt, &p, &where);
	if (r < 0) {
		*err = where;
		return false;
	}
	r = fdt_pack(fdt);
	if (r < 0) {
		*err = fdt_strerror(r);
		return false;
	}

	clean_inval_dcache(l->kernel, l->kernel_size);
	clean_inval_dcache(l->dtb, l->dtb_size);
	if (initrd_file)
		clean_inval_dcache(l->initrd, l->initrd_size);
	return true;
#endif
}

void linux_start(const struct linux_layout *l)
{
	register u64 x0 __asm__("x0") = l->dtb;
	register u64 x1 __asm__("x1") = 0;
	register u64 x2 __asm__("x2") = 0;
	register u64 x3 __asm__("x3") = 0;
	register u64 x4 __asm__("x4") = l->kernel;

	__asm__ volatile("msr daifset, #0xf\n"
			 "ic iallu\n"
			 "dsb sy\n"
			 "isb\n"
			 "br x4\n"
			 :
			 : "r"(x0), "r"(x1), "r"(x2), "r"(x3), "r"(x4)
			 : "memory");
	__builtin_unreachable();
}
