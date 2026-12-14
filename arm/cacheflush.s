@ The 'armf' resource: cleans the D-cache over the ARM blob's image and
@ invalidates the I-cache, so the code just copied and relocated through
@ the D-cache is what the CPU fetches. Called by palm/armlet.c through
@ PceNativeCall straight from its resource, before the image's first call.
@
@ UInt32 fn(const void *emul, void *userData, void *call68k)
@ userData: start and length, big-endian 32-bit words.
@ Returns 1 when done, 0 in user mode (no CP15 access there).
@
@ Clean D line by address (c7, c10, 1) every 16 bytes, which covers
@ 16- and 32-byte lines (ARM925T, ARM920T and ARM926, XScale), drain
@ the write buffer (c7, c10, 4), then invalidate the I-cache and, on
@ XScale, the branch target buffer (c7, c5, 0), and wait for CP15
@ (XScale's CPWAIT).
	.text
	.arm
	.align	2
	.global	pm_cache_flush
pm_cache_flush:
	stmfd	sp!, {r4, lr}
	mrs	r3, cpsr
	and	r3, r3, #0x1f
	cmp	r3, #0x10
	moveq	r0, #0
	beq	done
	ldrb	r2, [r1, #0]
	ldrb	r3, [r1, #1]
	orr	r2, r3, r2, lsl #8
	ldrb	r3, [r1, #2]
	orr	r2, r3, r2, lsl #8
	ldrb	r3, [r1, #3]
	orr	r2, r3, r2, lsl #8
	ldrb	r4, [r1, #4]
	ldrb	r3, [r1, #5]
	orr	r4, r3, r4, lsl #8
	ldrb	r3, [r1, #6]
	orr	r4, r3, r4, lsl #8
	ldrb	r3, [r1, #7]
	orr	r4, r3, r4, lsl #8
	add	r4, r2, r4
	bic	r2, r2, #15
clean:
	cmp	r2, r4
	bhs	cleaned
	mcr	p15, 0, r2, c7, c10, 1
	add	r2, r2, #16
	b	clean
cleaned:
	mov	r0, #0
	mcr	p15, 0, r0, c7, c10, 4
	mcr	p15, 0, r0, c7, c5, 0
	mrc	p15, 0, r0, c2, c0, 0
	mov	r0, r0
	sub	pc, pc, #4
	mov	r0, #1
done:
	ldmfd	sp!, {r4, lr}
	bx	lr
