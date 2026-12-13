/*
 * BL1 of the msoc boot chain: a stage that only passes control on.
 *
 * The Exynos chain has BL1 between the boot ROM and EPBL. Here it exists as a stage and
 * nothing more: the boot ROM loads it as a signed 4 KiB block (slot fwbl1), checks it and
 * enters it; BL1 jumps to EPBL (TF-A's BL2 at EL3, msoc_epbl.c). A stage that gets real
 * work later (clocks, PMIC) starts from this file.
 *
 * Entered from the boot ROM at EL3 with the MMU off and EPBL's arguments in x0-x3. Only x16
 * is written, so the arguments reach EPBL as the boot ROM set them.
 *
 * STUB_NEXT is the entry point of the next stage; scripts/tfa_build.sh passes it.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
	.text
	.globl	_start
_start:
	ldr	x16, next
	br	x16

	.balign	8
next:
	.quad	STUB_NEXT
