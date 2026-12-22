/* SPDX-License-Identifier: GPL-2.0 */
/*
 * s64 qtRuntimeTrampoline(s64 (*fn)(void *), void *arg, u64 stackTop)
 *
 * Calls fn(arg) on another stack (the Qt arena's) and comes back to the
 * caller's. The caller's sp, frame pointer and link register are kept on
 * the new stack, below its top.
 */
	.text
	.globl	qtRuntimeTrampoline
	.type	qtRuntimeTrampoline, %function
	.balign	4
qtRuntimeTrampoline:
	mov	x9, sp
	and	x2, x2, #~15
	sub	x2, x2, #32
	stp	x29, x30, [x2]
	str	x9, [x2, #16]
	mov	sp, x2
	mov	x29, xzr			/* end of the frame chain */
	mov	x9, x0
	mov	x0, x1
	blr	x9
	ldr	x9, [sp, #16]
	ldp	x29, x30, [sp]
	mov	sp, x9
	ret
	.size	qtRuntimeTrampoline, . - qtRuntimeTrampoline
