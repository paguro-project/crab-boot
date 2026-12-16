/* SPDX-License-Identifier: GPL-2.0 */
/*
 * crab-boot entry point.
 *
 * iBoot jumps here on the boot CPU with:
 *   - the MMU off (XNU's start.s builds its own V=P tables, so it is
 *     entered with translation disabled),
 *   - x0 = physical address of struct boot_args,
 *   - the CPU in EL2 (M1 has no EL3, see XNU pexpert/arm64/H13.h).
 *
 * The image is linked at address 0 as a position-independent executable
 * and relocates itself: the load address chosen by iBoot is not known in
 * advance. Only PC-relative addressing (adr) is used until relocation is
 * done, and the C code is built with -mcmodel=tiny (adr, +/-1 MiB), so it
 * does not depend on the load address being page aligned.
 *
 * With the MMU off every data access is Device-nGnRnE: all accesses must
 * be naturally aligned (the C code is built with -mstrict-align).
 */

#define R_AARCH64_RELATIVE	1027
#define EXC_FRAME_SIZE		(36 * 8)

	.section .text.entry, "ax"
	.globl	_start
_start:
	msr	daifset, #0xf
	mov	x19, x0				/* x19 = boot_args (PA) */
	adr	x20, _start			/* x20 = load base */

	mov	x0, #0				/* checkpoint 0: entered */
	mov	x1, x19
	bl	fb_mark

	/* Apply R_AARCH64_RELATIVE relocations (link base is 0). */
	adr	x1, __rela_start
	adr	x2, __rela_end
1:	cmp	x1, x2
	b.hs	2f
	ldp	x3, x4, [x1], #16		/* r_offset, r_info */
	ldr	x5, [x1], #8			/* r_addend */
	and	x4, x4, #0xffffffff
	cmp	x4, #R_AARCH64_RELATIVE
	b.ne	.Lhang				/* no console yet: just stop */
	add	x5, x5, x20
	str	x5, [x20, x3]
	b	1b
2:
	mov	x0, #1				/* checkpoint 1: relocated */
	mov	x1, x19
	bl	fb_mark

	/* Clear .bss (it is zero in the file, but be safe on re-entry). */
	adr	x1, __bss_start
	adr	x2, __bss_end
3:	cmp	x1, x2
	b.hs	4f
	str	xzr, [x1], #8
	b	3b
4:
	adr	x1, __stack_top
	mov	sp, x1

	/* Install exception vectors for the current EL. */
	adr	x2, exception_vectors
	mrs	x1, CurrentEL
	ubfx	x1, x1, #2, #2
	cmp	x1, #2
	b.ne	5f
	msr	vbar_el2, x2
	b	6f
5:	msr	vbar_el1, x2
6:	isb

	mov	x0, #2				/* checkpoint 2: stack + vectors */
	mov	x1, x19
	bl	fb_mark

	mov	x0, x19
	mov	x1, x20
	bl	crab_main

.Lhang:
	wfe
	b	.Lhang

/*
 * void fb_mark(u64 index, const struct boot_args *ba)
 *
 * Boot progress marker usable before any C code runs: paints a 48x48
 * white square at x = index * 64 px, top of the screen, straight into the
 * framebuffer iBoot left running (boot_args.Video, offsets from boot_args.h:
 * base @ 40, row_bytes @ 56). All-ones is white in both the 30-bit
 * (x2r10g10b10) and 32-bit formats. Uses only x0-x8, no stack.
 */
	.globl	fb_mark
fb_mark:
	cbz	x1, 9f
	ldr	x2, [x1, #40]			/* video.base */
	and	x2, x2, #~3			/* low 2 bits are flags */
	cbz	x2, 9f
	ldr	x3, [x1, #56]			/* video.row_bytes */
	mov	x4, #(64 * 4)
	madd	x2, x0, x4, x2
	mov	x5, #48				/* rows */
	mov	w6, #0xffffffff
1:	mov	x7, #48				/* pixels per row */
	mov	x8, x2
2:	str	w6, [x8], #4
	subs	x7, x7, #1
	b.ne	2b
	add	x2, x2, x3
	subs	x5, x5, #1
	b.ne	1b
9:	ret

/*
 * Exception vectors. M0 never expects an exception: every entry saves the
 * general-purpose registers and reports them on the framebuffer console.
 */
.macro VECTOR type
	.balign	0x80
	sub	sp, sp, #EXC_FRAME_SIZE
	stp	x0, x1, [sp, #(0 * 8)]
	stp	x2, x3, [sp, #(2 * 8)]
	stp	x4, x5, [sp, #(4 * 8)]
	stp	x6, x7, [sp, #(6 * 8)]
	stp	x8, x9, [sp, #(8 * 8)]
	stp	x10, x11, [sp, #(10 * 8)]
	stp	x12, x13, [sp, #(12 * 8)]
	stp	x14, x15, [sp, #(14 * 8)]
	stp	x16, x17, [sp, #(16 * 8)]
	stp	x18, x19, [sp, #(18 * 8)]
	stp	x20, x21, [sp, #(20 * 8)]
	stp	x22, x23, [sp, #(22 * 8)]
	stp	x24, x25, [sp, #(24 * 8)]
	stp	x26, x27, [sp, #(26 * 8)]
	stp	x28, x29, [sp, #(28 * 8)]
	str	x30, [sp, #(30 * 8)]
	mov	x0, #\type
	mov	x1, sp
	b	exception_common
.endm

	.text
	.balign	0x800
	.globl	exception_vectors
exception_vectors:
	VECTOR 0	/* current EL, SP0: sync */
	VECTOR 1	/* current EL, SP0: IRQ */
	VECTOR 2	/* current EL, SP0: FIQ */
	VECTOR 3	/* current EL, SP0: SError */
	VECTOR 4	/* current EL, SPx: sync */
	VECTOR 5	/* current EL, SPx: IRQ */
	VECTOR 6	/* current EL, SPx: FIQ */
	VECTOR 7	/* current EL, SPx: SError */
	VECTOR 8	/* lower EL, AArch64: sync */
	VECTOR 9	/* lower EL, AArch64: IRQ */
	VECTOR 10	/* lower EL, AArch64: FIQ */
	VECTOR 11	/* lower EL, AArch64: SError */
	VECTOR 12	/* lower EL, AArch32: sync */
	VECTOR 13	/* lower EL, AArch32: IRQ */
	VECTOR 14	/* lower EL, AArch32: FIQ */
	VECTOR 15	/* lower EL, AArch32: SError */

exception_common:
	bl	crab_exception
	b	.Lhang
