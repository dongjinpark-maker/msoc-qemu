/*
 * Last instructions of the bootloader. Called at its physical address through an identity
 * mapping, because LK runs in the upper half of the address space and the next instruction
 * after the MMU goes off is fetched from the physical address.
 *
 * arm64 Linux entry conditions: MMU off, data cache off, interrupts masked, x0 = physical
 * address of the dtb, x1..x3 = 0. The kernel should be entered at EL2 if the CPU has it
 * (it needs EL2 for KVM/pKVM). LK itself runs at EL1; when it was started at EL2 it left a
 * stub there (patches/lk/0006) that this code calls to get back.
 */
#include <lk/asm.h>

.section .text.linux_handoff_stub
.balign 64

/* must match ARM64_EL2_STUB_JUMP in LK's arch/arm64/asm.S */
#define ARM64_EL2_STUB_JUMP 0x4c4b4a32

/* void linux_handoff_stub(uint64_t entry, uint64_t dtb, uint64_t at_el2) */
FUNCTION(linux_handoff_stub)
    msr     daifset, #0xf

    mrs     x9, sctlr_el1
    bic     x9, x9, #(1 << 0)       /* M: MMU */
    bic     x9, x9, #(1 << 2)       /* C: data cache */
    msr     sctlr_el1, x9
    isb

    cbz     x2, 1f
    /* continue at the entry point in EL2: x1 = entry, x2 = dtb */
    mov     x2, x1
    mov     x1, x0
    movz    x0, #(ARM64_EL2_STUB_JUMP & 0xffff)
    movk    x0, #(ARM64_EL2_STUB_JUMP >> 16), lsl #16
    hvc     #0
    b       .                       /* the stub does not return */
1:
    mov     x9, x0
    mov     x0, x1
    mov     x1, xzr
    mov     x2, xzr
    mov     x3, xzr
    br      x9
END_FUNCTION(linux_handoff_stub)
