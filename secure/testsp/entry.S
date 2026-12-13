/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * msoc test partition: entry, exception vectors and the calls into the partition manager.
 * The C part is testsp.c.
 *
 * The partition manager (Hafnium, S-EL2) enters _start at S-EL1 with the MMU off and
 * interrupts masked. The image is linked at the address it is loaded at (testsp.ld).
 */

	.section .text.boot, "ax"
	.globl	_start
_start:
	adrp	x9, vectors
	add	x9, x9, :lo12:vectors
	msr	vbar_el1, x9
	adrp	x9, stack_top
	add	x9, x9, :lo12:stack_top
	mov	sp, x9

	/* RAM keeps its content over a reset of the machine: clear .bss */
	adrp	x9, __bss_start
	add	x9, x9, :lo12:__bss_start
	adrp	x10, __bss_end
	add	x10, x10, :lo12:__bss_end
1:	cmp	x9, x10
	b.hs	2f
	str	xzr, [x9], #8
	b	1b
2:	isb
	bl	main
	b	.

/*
 * void ffa_smc(struct ffa_regs *r);	FF-A call: x0-x7 in and out
 * void hf_hvc(struct ffa_regs *r);	Hafnium's own calls for a partition (interrupts)
 */
	.macro	call8 insn
	stp	x29, x30, [sp, #-32]!
	str	x19, [sp, #16]
	mov	x19, x0
	ldp	x0, x1, [x19, #0]
	ldp	x2, x3, [x19, #16]
	ldp	x4, x5, [x19, #32]
	ldp	x6, x7, [x19, #48]
	\insn	#0
	stp	x0, x1, [x19, #0]
	stp	x2, x3, [x19, #16]
	stp	x4, x5, [x19, #32]
	stp	x6, x7, [x19, #48]
	ldr	x19, [sp, #16]
	ldp	x29, x30, [sp], #32
	ret
	.endm

	.text
	.globl	ffa_smc
ffa_smc:
	call8	smc

	.globl	hf_hvc
hf_hvc:
	call8	hvc

/*
 * Virtual interrupt from the partition manager. The handler makes calls into the partition
 * manager, which may change x0-x17; ELR_EL1 and SPSR_EL1 stay as they are, since nothing
 * else is taken to S-EL1 while it runs.
 */
irq:
	sub	sp, sp, #176
	stp	x0, x1, [sp, #0]
	stp	x2, x3, [sp, #16]
	stp	x4, x5, [sp, #32]
	stp	x6, x7, [sp, #48]
	stp	x8, x9, [sp, #64]
	stp	x10, x11, [sp, #80]
	stp	x12, x13, [sp, #96]
	stp	x14, x15, [sp, #112]
	stp	x16, x17, [sp, #128]
	stp	x18, x29, [sp, #144]
	str	x30, [sp, #160]
	bl	irq_handler
	ldp	x0, x1, [sp, #0]
	ldp	x2, x3, [sp, #16]
	ldp	x4, x5, [sp, #32]
	ldp	x6, x7, [sp, #48]
	ldp	x8, x9, [sp, #64]
	ldp	x10, x11, [sp, #80]
	ldp	x12, x13, [sp, #96]
	ldp	x14, x15, [sp, #112]
	ldp	x16, x17, [sp, #128]
	ldp	x18, x29, [sp, #144]
	ldr	x30, [sp, #160]
	add	sp, sp, #176
	eret

/* anything else is unexpected: say what it was and stop, where a debugger finds the CPU */
fault:
	mrs	x0, esr_el1
	mrs	x1, elr_el1
	mrs	x2, far_el1
	bl	fault_report
	b	.

	.macro	ventry target
	.balign	0x80
	b	\target
	.endm

	.balign	0x800
vectors:
	/* current EL with SP_EL0 (not used) */
	ventry	fault
	ventry	fault
	ventry	fault
	ventry	fault
	/* current EL with SP_ELx: synchronous, IRQ, FIQ, SError */
	ventry	fault
	ventry	irq
	ventry	fault
	ventry	fault
	/* lower EL: the partition has none */
	.rept	8
	ventry	fault
	.endr

	.section .bss, "aw", %nobits
	.balign	16
	.space	16384
stack_top:
