/* SPDX-License-Identifier: MPL-2.0 */
/* Linux system calls of a Mode B guest on ARM (linux_kernel.h). */
	.syntax unified
	.arm
	.text

/* lk_call(a, b, c, d, e, f, number) */
	.global lk_call
	.type lk_call, %function
	.balign 4
lk_call:
	push	{r4, r5, r7, lr}
	ldr	r4, [sp, #16]
	ldr	r5, [sp, #20]
	ldr	r7, [sp, #24]
	svc	#0
	pop	{r4, r5, r7, pc}
	.size lk_call, . - lk_call

/* lk_thread(flags, stack_top, tid, thread, entry): clone(flags, stack, tid,
 * thread, tid). The thread finds its two words on its own stack. */
	.global lk_thread
	.type lk_thread, %function
	.balign 4
lk_thread:
	push	{r4, r7, lr}
	ldr	ip, [sp, #12]
	bic	r1, r1, #7
	str	ip, [r1, #-8]!
	str	r3, [r1, #4]
	mov	r4, r2
	mov	r7, #120
	svc	#0
	cmp	r0, #0
	popne	{r4, r7, pc}
	mov	fp, #0
	mov	lr, #0
	pop	{r1, r2}
	mov	r0, r2
	blx	r1
	udf	#0
	.size lk_thread, . - lk_thread

/* lk_exit_unmap(stack, len): munmap, then exit, without a stack. */
	.global lk_exit_unmap
	.type lk_exit_unmap, %function
	.balign 4
lk_exit_unmap:
	mov	r7, #91
	svc	#0
	mov	r0, #0
	mov	r7, #1
	svc	#0
	udf	#0
	.size lk_exit_unmap, . - lk_exit_unmap

	.section .note.GNU-stack, "", %progbits
