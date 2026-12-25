/*
 * Start code, exception vectors and the accesses of the SError test (serror.c).
 * One vector table serves EL3, EL2 and EL1: the C handler looks at CurrentEL.
 */
	.section .text.start, "ax"
	.globl _start
_start:
	adrp	x0, __bss_start
	add	x0, x0, :lo12:__bss_start
	adrp	x1, __bss_end
	add	x1, x1, :lo12:__bss_end
1:	cmp	x0, x1
	b.hs	2f
	str	xzr, [x0], #8
	b	1b
2:	adrp	x0, stack_el3
	add	x0, x0, :lo12:stack_el3
	add	sp, x0, #0x1000
	adrp	x0, stack_el2
	add	x0, x0, :lo12:stack_el2
	add	x0, x0, #0x1000
	msr	sp_el2, x0
	adrp	x0, stack_el1
	add	x0, x0, :lo12:stack_el1
	add	x0, x0, #0x1000
	msr	sp_el1, x0
	adr	x0, vectors
	msr	vbar_el3, x0
	msr	vbar_el2, x0
	msr	vbar_el1, x0
	isb
	bl	main
	b	.

/* The instructions under test. A return ends the block of code QEMU runs in one piece. */
	.globl do_store, store_insn, do_load, load_insn, do_esb
do_store:
store_insn:
	str	w1, [x0]
	ret
do_load:
load_insn:
	ldr	w0, [x0]
	ret
do_esb:
	hint	#16
	ret

/*
 * run_at(spsr, fn): run fn() at the Exception level and with the masks that spsr gives,
 * then come back. The way back is an SMC, which the handler below turns into a return
 * from this function.
 */
	.globl run_at
run_at:
	stp	x29, x30, [sp, #-96]!
	stp	x19, x20, [sp, #16]
	stp	x21, x22, [sp, #32]
	stp	x23, x24, [sp, #48]
	stp	x25, x26, [sp, #64]
	stp	x27, x28, [sp, #80]
	mov	x9, sp
	adrp	x10, el3_sp
	str	x9, [x10, :lo12:el3_sp]
	msr	spsr_el3, x0
	adr	x2, 1f
	msr	elr_el3, x2
	eret
1:	blr	x1
	smc	#0
	b	.
el3_return:
	adrp	x10, el3_sp
	ldr	x9, [x10, :lo12:el3_sp]
	mov	sp, x9
	ldp	x19, x20, [sp, #16]
	ldp	x21, x22, [sp, #32]
	ldp	x23, x24, [sp, #48]
	ldp	x25, x26, [sp, #64]
	ldp	x27, x28, [sp, #80]
	ldp	x29, x30, [sp], #96
	ret

	.macro	slot n
	.balign	128
	stp	x29, x30, [sp, #-16]!
	mov	x29, #\n
	b	exc_common
	.endm

	.balign	2048
vectors:
	slot 0
	slot 1
	slot 2
	slot 3
	slot 4
	slot 5
	slot 6
	slot 7
	slot 8
	slot 9
	slot 10
	slot 11
	slot 12
	slot 13
	slot 14
	slot 15

exc_common:
	stp	x0, x1, [sp, #-160]!
	stp	x2, x3, [sp, #16]
	stp	x4, x5, [sp, #32]
	stp	x6, x7, [sp, #48]
	stp	x8, x9, [sp, #64]
	stp	x10, x11, [sp, #80]
	stp	x12, x13, [sp, #96]
	stp	x14, x15, [sp, #112]
	stp	x16, x17, [sp, #128]
	str	x18, [sp, #144]
	mov	x0, x29
	bl	c_exc
	cbnz	x0, el3_return
	ldp	x2, x3, [sp, #16]
	ldp	x4, x5, [sp, #32]
	ldp	x6, x7, [sp, #48]
	ldp	x8, x9, [sp, #64]
	ldp	x10, x11, [sp, #80]
	ldp	x12, x13, [sp, #96]
	ldp	x14, x15, [sp, #112]
	ldp	x16, x17, [sp, #128]
	ldr	x18, [sp, #144]
	ldp	x0, x1, [sp], #160
	ldp	x29, x30, [sp], #16
	eret

	.bss
	.balign	16
stack_el3:	.space 0x1000
stack_el2:	.space 0x1000
stack_el1:	.space 0x1000
el3_sp:		.quad 0
