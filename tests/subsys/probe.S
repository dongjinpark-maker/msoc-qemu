/*
 * Probe firmware for the sub-system test (tests/subsys/subsys_test.py). It runs on a core of
 * an msoc sub-system and shows, through the mailbox to the AP, that the core starts from the
 * vector table in its SRAM, reaches the SoC's registers through its windows, and takes the
 * mailbox interrupt.
 *
 *   at start:  ISSR0 = chip ID read through the window, ISSR1 = "MSOC", ISSR2 = tick counter,
 *              ISSR5 += 1 (counts the cores that started), then interrupt 16 to the AP
 *   at each mailbox interrupt: ISSR4 = ~ISSR3, then interrupt 17 to the AP
 *
 * Built for a Cortex-M55 with MBOX set to the address of the sub-system's mailbox in its own
 * memory map (AP address + 0x9000_0000).
 *
 * SPDX-License-Identifier: MIT
 */
	.syntax	unified
	.cpu	cortex-m55
	.thumb

#define CHIPID		0xa0000000	/* AP 0x10000000 */
#define TICK		0xa4900090	/* AP 0x14900090 */
#define MBOX_INTGR0	0x08
#define MBOX_INTCR1	0x20
#define MBOX_INTSR1	0x28
#define MBOX_ISSR(n)	(0x100 + 4 * (n))
#define NVIC_ISER0	0xe000e100

	.section .vectors, "a"
	.word	0x00001000		/* initial stack pointer, inside the SRAM */
	.word	reset
	.rept	14
	.word	hang		/* exceptions 2..15 */
	.endr
	.word	mailbox_irq		/* interrupt 0: mailbox to the AP */

	.text
	.globl	reset
	.thumb_func
reset:
	ldr	r4, =MBOX
	ldr	r0, =CHIPID
	ldr	r0, [r0]
	str	r0, [r4, #MBOX_ISSR(0)]
	ldr	r0, =0x4d534f43		/* "MSOC" */
	str	r0, [r4, #MBOX_ISSR(1)]
	ldr	r0, =TICK
	ldr	r0, [r0]
	str	r0, [r4, #MBOX_ISSR(2)]
	ldr	r0, [r4, #MBOX_ISSR(5)]
	adds	r0, r0, #1
	str	r0, [r4, #MBOX_ISSR(5)]
	ldr	r1, =NVIC_ISER0
	movs	r0, #1
	str	r0, [r1]
	cpsie	i
	ldr	r0, =0x00010000		/* interrupt 16 of group 0: to the AP */
	str	r0, [r4, #MBOX_INTGR0]
1:	wfi
	b	1b

	.thumb_func
mailbox_irq:
	ldr	r2, =MBOX
	ldr	r0, [r2, #MBOX_INTSR1]
	str	r0, [r2, #MBOX_INTCR1]
	ldr	r0, [r2, #MBOX_ISSR(3)]
	mvns	r0, r0
	str	r0, [r2, #MBOX_ISSR(4)]
	ldr	r0, =0x00020000		/* interrupt 17 of group 0 */
	str	r0, [r2, #MBOX_INTGR0]
	bx	lr

	.thumb_func
hang:
	b	hang
	.ltorg
