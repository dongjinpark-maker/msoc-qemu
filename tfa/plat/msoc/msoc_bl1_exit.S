/*
 * How the boot ROM (TF-A BL1) of the msoc chain leaves: at EL3, into BL1.
 *
 * TF-A's BL1 leaves through el3_exit, an ERET into a BL2 at S-EL1. In this chain what
 * follows the boot ROM runs at EL3: BL1 (stage_stub.S), then EPBL, which is TF-A's BL2 built
 * for EL3 (msoc_epbl.c). So the link wraps el3_exit for this image (BL1_LDFLAGS in
 * platform.mk) and the boot ROM ends here, the way TF-A's own exit to a BL2 at EL3 does
 * (bl1_run_bl2_in_root): MMU off, the arguments in x0-x3. The jump goes to BL1, which
 * passes the arguments on untouched.
 *
 * bl1_prepare_next_image() has made a context for the next image by then, for S-EL1 as
 * TF-A expects. Only the arguments are taken from it: EPBL sets the EL3 registers up itself
 * when it starts.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <arch.h>
#include <asm_macros.S>
#include <context.h>

#include <msoc_boot0.h>

	.globl	__wrap_el3_exit

func __wrap_el3_exit
	bl	console_flush

	/* EPBL's arguments, kept in registers over the MMU switch */
	mov	x0, #SECURE
	bl	cm_get_context
	ldp	x21, x22, [x0, #CTX_GPREGS_OFFSET + CTX_GPREG_X0]
	ldp	x23, x24, [x0, #CTX_GPREGS_OFFSET + CTX_GPREG_X2]

	/* An image entered at EL3 finds the MMU off and sets up its own address space. */
	bl	disable_mmu_icache_el3
	tlbi	alle3
	dsb	ish
	isb

	mov	x0, x21
	mov	x1, x22
	mov	x2, x23
	mov	x3, x24
	mov_imm	x16, MSOC_FWBL1_BASE
	br	x16
endfunc __wrap_el3_exit
