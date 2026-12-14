@ unsigned long pm_arm_on_stack(unsigned long (*fn)(void *), void *arg, void *top)
@ Calls fn(arg) with sp at top, then puts the caller's sp back. The blob
@ runs on its own stack so it doesn't depend on how much of the OS's
@ native stack is left.
	.text
	.arm
	.align	2
	.global	pm_arm_on_stack
pm_arm_on_stack:
	stmfd	sp!, {r4, lr}
	mov	r4, sp
	mov	sp, r2
	mov	r3, r0
	mov	r0, r1
	mov	lr, pc
	bx	r3
	mov	sp, r4
	ldmfd	sp!, {r4, lr}
	bx	lr
