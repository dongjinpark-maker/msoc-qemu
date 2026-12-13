/*
 * Kernel handoff for upstream LK on arm64.
 *
 * The Exynos850 LK runs identity mapped (no kernel VM), so it switches the MMU off and
 * calls the kernel from C. Upstream LK runs at high virtual addresses; the handoff stub is
 * mapped at its physical address in a throwaway address space first.
 */
#include <target/board.h>

#include <arch/arm64.h>
#include <arch/interrupts.h>
#include <arch/ops.h>
#include <kernel/vm.h>
#include <lk/debug.h>
#include <lk/err.h>
#include <stdio.h>

void linux_handoff_stub(uint64_t entry, uint64_t dtb, uint64_t at_el2);

bool board_kernel_at_el2(void) {
    return arm64_get_boot_el() == 2;
}

void board_jump_to_kernel(paddr_t entry, paddr_t dtb) {
    const paddr_t stub_pa = vaddr_to_paddr((void *)linux_handoff_stub);
    const paddr_t map_pa = ROUNDDOWN(stub_pa, PAGE_SIZE);
    void *map_va = (void *)map_pa;
    vmm_aspace_t *aspace;

    status_t err = vmm_create_aspace(&aspace, "handoff", 0);
    if (err == NO_ERROR) {
        /* two pages in case the stub ever grows across a page boundary */
        err = vmm_alloc_physical(aspace, "handoff", 2 * PAGE_SIZE, &map_va, 0, map_pa,
                                 VMM_FLAG_VALLOC_SPECIFIC,
                                 ARCH_MMU_FLAG_PERM_READ | ARCH_MMU_FLAG_PERM_EXECUTE);
    }
    if (err != NO_ERROR) {
        panic("handoff: cannot map the stub at %#lx (%d)\n", stub_pa, err);
    }

    arch_disable_ints();
    board_quiesce();
    vmm_set_active_aspace(aspace);

    ((void (*)(uint64_t, uint64_t, uint64_t))stub_pa)(entry, dtb, board_kernel_at_el2());
    __UNREACHABLE;
}
