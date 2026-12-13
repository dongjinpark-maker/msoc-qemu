/*
 * EPBL (TF-A BL2 at EL3): the way down to BL2 at non-secure EL1 and back.
 *
 * msoc_enter_bl2() is called from C (msoc_epbl.c) with the EL3 and EL2 registers set for a
 * non-secure AArch64 EL1. It keeps the caller's registers on the C stack, puts its own
 * exception vectors in VBAR_EL3 and does the ERET. BL2 comes back with an SMC: the vector
 * for a synchronous exception from a lower EL picks the C stack up again, puts EPBL's
 * vectors back and returns to the caller of msoc_enter_bl2() with the value BL2 had in x0.
 * Any other exception taken while BL2 runs is reported and stops the boot.
 *
 * TF-A's C code at EL3 runs on SP_EL0; SP_EL3 is not set up in this image, so nothing here
 * touches the stack before SP_EL0 is selected again and reloaded: BL2 can change SP_EL0.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <arch.h>
#include <asm_macros.S>

	.globl	msoc_enter_bl2

#define FRAME_SIZE	112
#define FRAME_VBAR	96	/* VBAR_EL3 and DAIF of the caller */

/* uint64_t msoc_enter_bl2(uintptr_t entry); */
func msoc_enter_bl2
	stp	x19, x20, [sp, #-FRAME_SIZE]!
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	stp	x25, x26, [sp, #48]
	stp	x27, x28, [sp, #64]
	stp	x29, x30, [sp, #80]
	mrs	x9, vbar_el3
	mrs	x10, daif
	stp	x9, x10, [sp, #FRAME_VBAR]

	mov	x9, sp
	adrp	x10, msoc_epbl_sp
	str	x9, [x10, :lo12:msoc_epbl_sp]

	adr	x9, msoc_epbl_bl2_vectors
	msr	vbar_el3, x9
	msr	elr_el3, x0
	mov	x9, #SPSR_64(MODE_EL1, MODE_SP_ELX, DISABLE_ALL_EXCEPTIONS)
	msr	spsr_el3, x9
	exception_return
endfunc msoc_enter_bl2

	/* An exception was taken while BL2 ran. x9: 0 for the vector BL2's SMC arrives at */
func msoc_epbl_bl2_back
	msr	spsel, #MODE_SP_EL0
	adrp	x10, msoc_epbl_sp
	ldr	x10, [x10, :lo12:msoc_epbl_sp]
	mov	sp, x10
	ldp	x10, x11, [sp, #FRAME_VBAR]
	msr	vbar_el3, x10
	isb

	cbnz	x9, 1f
	mrs	x10, esr_el3
	ubfx	x10, x10, #ESR_EC_SHIFT, #ESR_EC_LENGTH
	cmp	x10, #EC_AARCH64_SMC
	b.ne	1f

	msr	daif, x11
	ldp	x21, x22, [sp, #16]
	ldp	x23, x24, [sp, #32]
	ldp	x25, x26, [sp, #48]
	ldp	x27, x28, [sp, #64]
	ldp	x29, x30, [sp, #80]
	ldp	x19, x20, [sp], #FRAME_SIZE
	ret
1:
	mov	x0, x9
	mrs	x1, esr_el3
	mrs	x2, elr_el3
	mrs	x3, far_el3
	bl	msoc_epbl_bl2_unexpected
	no_ret	plat_panic_handler
endfunc msoc_epbl_bl2_back

	.macro	epbl_vector name, number
vector_entry \name
	mov	x9, #\number
	b	msoc_epbl_bl2_back
end_vector_entry \name
	.endm

vector_base msoc_epbl_bl2_vectors
	/* current EL with SP_EL0 */
	epbl_vector	epbl_sync_sp0, 1
	epbl_vector	epbl_irq_sp0, 2
	epbl_vector	epbl_fiq_sp0, 3
	epbl_vector	epbl_serror_sp0, 4
	/* current EL with SP_ELx */
	epbl_vector	epbl_sync_spx, 5
	epbl_vector	epbl_irq_spx, 6
	epbl_vector	epbl_fiq_spx, 7
	epbl_vector	epbl_serror_spx, 8
	/* lower EL, AArch64: the synchronous one is where BL2's SMC arrives */
	epbl_vector	epbl_sync_a64, 0
	epbl_vector	epbl_irq_a64, 10
	epbl_vector	epbl_fiq_a64, 11
	epbl_vector	epbl_serror_a64, 12
	/* lower EL, AArch32 */
	epbl_vector	epbl_sync_a32, 13
	epbl_vector	epbl_irq_a32, 14
	epbl_vector	epbl_fiq_a32, 15
	epbl_vector	epbl_serror_a32, 16
