/* SPDX-License-Identifier: GPL-2.0 */
/*
 * QEMU stand-in for the iBoot handoff: enter crab-boot at EL2, MMU off,
 * with x0 = physical address of boot_args. Addresses come from -D flags
 * set by run.py.
 */
	.text
	.globl	_stub
_stub:
	msr	daifset, #0xf
	ldr	x0, =BOOT_ARGS_PA
	ldr	x1, =IMAGE_PA
	br	x1
	.ltorg
