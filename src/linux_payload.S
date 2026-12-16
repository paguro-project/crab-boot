/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Stage 1 Linux payload (CRAB_STAGE1_DIR in CMakeLists.txt): the kernel
 * Image, the device tree and the initramfs, appended to the image in the
 * .payload section (see linker.ld). Only `linux_payload` is referenced
 * from C, through offsets relative to it: the blobs themselves are beyond
 * the +-1 MiB reach of -mcmodel=tiny.
 */

	.section .payload, "a"
	.balign 16384
	.global linux_payload
linux_payload:
.Lkernel:
	.incbin CRAB_LINUX_IMAGE
.Lkernel_end:
	.balign 16384
.Ldtb:
	.incbin CRAB_LINUX_DTB
.Ldtb_end:
	.balign 16384
.Linitrd:
	.incbin CRAB_LINUX_INITRD
.Linitrd_end:
	.balign 16384

	.section .rodata.linux_payload, "a"
	.balign 8
	.global linux_payload_layout
linux_payload_layout:
	.quad .Lkernel - linux_payload, .Lkernel_end - .Lkernel
	.quad .Ldtb - linux_payload, .Ldtb_end - .Ldtb
	.quad .Linitrd - linux_payload, .Linitrd_end - .Linitrd
