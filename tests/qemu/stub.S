/* SPDX-License-Identifier: GPL-2.0 */
/*
 * QEMU stand-in for the iBoot handoff: enter crab-boot at EL2, MMU off,
 * with x0 = physical address of bootArgs. Addresses come from -D flags
 * set by run.py.
 */
	.text
	.globl	_stub
_stub:
	msr	daifset, #0xf
#ifdef XHCI_BAR_PA
	/*
	 * QEMU has no firmware to assign PCI BARs, so do it here: find the
	 * qemu-xhci (1b36:000d) on bus 0 of the virt ECAM (0x3f000000), give
	 * it BAR0 = XHCI_BAR_PA (inside the PCIe MMIO window) and enable
	 * memory space + bus mastering. The synthetic ADT advertises the same
	 * address as the xhci node reg.
	 */
	ldr	x2, =0x3f000000
	mov	x3, #0
1:	lsl	x4, x3, #12
	add	x4, x2, x4
	ldr	w5, [x4]
	lsr	w6, w5, #16
	cmp	w6, #0x000d
	b.ne	2f
	movz	w7, #0x1b36
	lsl	w6, w5, #16
	lsr	w6, w6, #16
	cmp	w6, w7
	b.ne	2f
	mov	w6, #-1
	str	w6, [x4, #0x10]		/* size probe */
	ldr	x8, =XHCI_BAR_PA
	str	w8, [x4, #0x10]
	lsr	x8, x8, #32
	str	w8, [x4, #0x14]		/* BAR1 (64-bit base hi) */
	ldrh	w6, [x4, #4]		/* command reg */
	orr	w6, w6, #0x6		/* mem space + bus master */
	strh	w6, [x4, #4]
2:	add	x3, x3, #1
	cmp	x3, #256
	b.lt	1b
#endif
#ifdef RAMFB_PA
	/*
	 * Show the framebuffer in the QEMU window (-device ramfb): find
	 * "etc/ramfb" in the fw_cfg file directory, then write its RAMFBCfg
	 * (QEMU hw/display/ramfb.c: addr, fourcc, flags, width, height,
	 * stride, all big-endian) with a fw_cfg DMA write. fw_cfg on virt:
	 * data at +0, selector at +8, DMA address at +0x10; the registers
	 * are big-endian, the data register reads bytes in stream order.
	 */
	ldr	x2, =0x09020000
	mov	w3, #0x1900		/* FW_CFG_FILE_DIR (0x19), big-endian */
	strh	w3, [x2, #8]
	ldr	w4, [x2]
	rev	w4, w4			/* number of files */
	ldr	x10, =0x666d61722f637465	/* "etc/ramf" */
3:	cbz	w4, 6f
	sub	w4, w4, #1
	ldr	x5, [x2]		/* size (4), select (2), reserved (2) */
	ldr	x6, [x2]		/* name[0..7] */
	ldr	x7, [x2]		/* name[8..15] */
	mov	x8, #5
4:	ldr	x9, [x2]		/* rest of the name */
	subs	x8, x8, #1
	b.ne	4b
	cmp	x6, x10
	b.ne	3b
	cmp	x7, #0x62		/* "b", then NULs */
	b.ne	3b
	ubfx	x5, x5, #32, #16
	rev16	w5, w5			/* the file's selector */

	adr	x11, 7f			/* RAMFBCfg */
	ldr	x12, =RAMFB_PA
	rev	x12, x12
	str	x12, [x11]
	ldr	w12, =RAMFB_FOURCC
	rev	w12, w12
	str	w12, [x11, #8]
	str	wzr, [x11, #12]
	ldr	w12, =RAMFB_W
	rev	w12, w12
	str	w12, [x11, #16]
	ldr	w12, =RAMFB_H
	rev	w12, w12
	str	w12, [x11, #20]
	ldr	w12, =RAMFB_STRIDE
	rev	w12, w12
	str	w12, [x11, #24]

	adr	x13, 8f			/* FWCfgDmaAccess */
	lsl	w12, w5, #16
	orr	w12, w12, #0x18		/* select + write */
	rev	w12, w12
	str	w12, [x13]
	mov	w12, #28
	rev	w12, w12
	str	w12, [x13, #4]
	rev	x12, x11
	str	x12, [x13, #8]
	rev	x12, x13
	str	x12, [x2, #0x10]	/* starts the transfer */
5:	ldr	w12, [x13]		/* 0 once done (error bit 0) */
	rev	w12, w12
	bic	w12, w12, #1
	cbnz	w12, 5b
6:
#endif
	ldr	x0, =BOOT_ARGS_PA
	ldr	x1, =IMAGE_PA
	br	x1
	.ltorg
#ifdef RAMFB_PA
	.balign	16
7:	.space	32
8:	.space	16
#endif
