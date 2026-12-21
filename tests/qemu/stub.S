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
	ldr	x0, =BOOT_ARGS_PA
	ldr	x1, =IMAGE_PA
	br	x1
	.ltorg
