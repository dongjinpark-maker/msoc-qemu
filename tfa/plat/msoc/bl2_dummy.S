/*
 * BL2 of the msoc boot chain: the system initialisation stage, in the non-secure world.
 *
 * In the Exynos chain BL2 runs at non-secure EL1 and brings the system up as far as the
 * later images need it (DRAM above all). EPBL enters it with an ERET and gets control back
 * with an SMC. On this machine the DRAM works from reset and there are no clocks or PMIC to
 * set up, so the stage has nothing to do: it says where it runs and returns. Real
 * initialisation code starts from this file.
 *
 * Entered from EPBL at non-secure EL1 with the MMU off. No stack, registers only. It is
 * loaded into DRAM (MSOC_BL2_BASE): the internal RAM of this machine is secure only.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <msoc_boot0.h>

#define UART_BASE		0x10840000	/* console PL011, set up by the boot ROM */
#define UARTDR			0x00
#define UARTFR			0x18
#define UARTFR_TXFF_BIT		5

	.text
	.globl	_start
_start:
	adr	x9, msg_el
	bl	puts
	mrs	x11, CurrentEL
	ubfx	x11, x11, #2, #2
	add	w11, w11, #'0'
	bl	putc
	adr	x9, msg_rest
	bl	puts

	/* back to EPBL */
	ldr	x0, done
	smc	#0
stay:	b	stay

	/* x9: string. Uses x10-x13 */
puts:
	mov	x13, x30
1:	ldrb	w11, [x9], #1
	cbz	w11, 2f
	bl	putc
	b	1b
2:	ret	x13

	/* w11: character. Uses x10, x12 */
putc:
	mov	x10, #UART_BASE
1:	ldr	w12, [x10, #UARTFR]
	tbnz	w12, #UARTFR_TXFF_BIT, 1b
	str	w11, [x10, #UARTDR]
	ret

	.balign	8
done:
	.quad	MSOC_SMC_BL2_DONE
msg_el:
	.asciz	"NOTICE:  BL2: system initialisation at EL"
msg_rest:
	.asciz	": nothing to do on this machine\r\n"
