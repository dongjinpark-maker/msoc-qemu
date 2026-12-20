/*
 * ESCA firmware: vector table and reset code. The image is loaded to the start of the
 * sub-system's SRAM, which is address 0 for the core.
 */
	.syntax unified
	.thumb

	.section .vectors, "a"
	.word	__stack_top
	.word	reset_handler
	.rept	12
	.word	fault_handler		/* NMI ... reserved: none of them is expected */
	.endr
	.word	pendsv_handler		/* handles the requests the mailbox handler took */
	.word	fault_handler		/* SysTick: not used yet */
	.word	mbox_irq_handler	/* interrupt 0: mailbox, request from the AP */
	.rept	31
	.word	fault_handler
	.endr

	.text
	.thumb_func
	.globl	reset_handler
	.type	reset_handler, %function
reset_handler:
	ldr	r0, =__bss_start
	ldr	r1, =__bss_end
	movs	r2, #0
1:	cmp	r0, r1
	bhs	2f
	str	r2, [r0], #4
	b	1b
2:	bl	main
	.thumb_func
	.globl	fault_handler
	.type	fault_handler, %function
fault_handler:
	cpsid	i
3:	wfi
	b	3b
