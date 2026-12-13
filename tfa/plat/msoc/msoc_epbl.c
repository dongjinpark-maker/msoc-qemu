/*
 * EPBL of the msoc boot chain: TF-A's BL2, run at EL3.
 *
 * Chain: iROM -> BL1 -> EPBL -> BL2 -> EPBL -> EL3_Monitor -> LK. EPBL is the stage that
 * loads and checks what follows; TF-A's BL2 does exactly that, so EPBL is TF-A's BL2 built
 * to run at EL3 (BL2_RUNS_AT_EL3, entered from BL1 with the MMU off). Its exception vectors
 * and its jump to the EL3 monitor are TF-A's (bl2_el3_exceptions, bl2_run_next_image()).
 *
 * What this file adds is the stage in between: BL2, the system initialisation stage of the
 * Exynos chain, which runs at non-secure EL1. Before EPBL loads the other images it loads
 * and checks the bl2 slot, enters BL2 with an ERET and waits for BL2's SMC
 * (msoc_epbl_bl2.S). On this machine BL2 has nothing to initialise (bl2_dummy.S).
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <errno.h>
#include <stdbool.h>

#include <platform_def.h>

#include <arch.h>
#include <arch_helpers.h>
#include <common/debug.h>
#include <drivers/console.h>
#include <lib/xlat_tables/xlat_mmu_helpers.h>
#include <plat/common/platform.h>

#include <msoc_boot0.h>
#include <msoc_secure_boot.h>

/* C stack pointer of EPBL while BL2 runs (msoc_epbl_bl2.S) */
uint64_t msoc_epbl_sp;

uint64_t msoc_enter_bl2(uintptr_t entry);
int msoc_load_bl2_stage(const char **name, uintptr_t *base, size_t *size);
void msoc_epbl_bl2_unexpected(u_register_t vector, u_register_t esr, u_register_t elr,
			      u_register_t far);
void __wrap_enable_mmu_el1(unsigned int flags);

/*
 * The QEMU platform's BL2 setup turns on the MMU of EL1 (plat/qemu/common/qemu_bl2_setup.c).
 * This BL2 is at EL3 and its translation tables are made for EL3; the link sends the call
 * here (BL2_LDFLAGS in platform.mk).
 */
void __wrap_enable_mmu_el1(unsigned int flags)
{
	enable_mmu_el3(flags);
}

/* Called from msoc_epbl_bl2.S; the caller stops the boot. vector 0 is the SMC's vector. */
void msoc_epbl_bl2_unexpected(u_register_t vector, u_register_t esr, u_register_t elr,
			      u_register_t far)
{
	ERROR("EPBL: exception while BL2 ran: vector %lu, ESR_EL3 0x%lx, ELR_EL3 0x%lx, FAR_EL3 0x%lx\n",
	      vector, esr, elr, far);
}

/*
 * Run BL2 at non-secure EL1 and come back when it issues an SMC. EL2 exists on this machine
 * but is not used here: it is set up so that EL1 is AArch64 and nothing traps, as TF-A does
 * for a non-secure EL1 payload. What is changed is put back afterwards, so the stages that
 * follow find the registers as before. from_spsr: SPSR_EL3 of the SMC, the state BL2 was in.
 */
static uint64_t run_bl2(uintptr_t entry, u_register_t *from_spsr, bool *from_ns)
{
	const bool has_el2 = el_implemented(2) != EL_IMPL_NONE;
	const u_register_t scr = read_scr_el3();
	const u_register_t sctlr_el1 = read_sctlr_el1();
	u_register_t hcr = 0U, cptr = 0U, cnthctl = 0U, cntvoff = 0U, vpidr = 0U, vmpidr = 0U;
	uint64_t ret;

	if (has_el2) {
		hcr = read_hcr_el2();
		cptr = read_cptr_el2();
		cnthctl = read_cnthctl_el2();
		cntvoff = read_cntvoff_el2();
		vpidr = read_vpidr_el2();
		vmpidr = read_vmpidr_el2();

		write_hcr_el2(HCR_RW_BIT | HCR_API_BIT | HCR_APK_BIT);
		write_cptr_el2(CPTR_EL2_RESET_VAL);
		write_cnthctl_el2(EL1PCEN_BIT | EL1PCTEN_BIT);
		write_cntvoff_el2(0U);
		write_vpidr_el2(read_midr_el1());
		write_vmpidr_el2(read_mpidr_el1());
	}
	write_sctlr_el1(SCTLR_EL1_RES1);
	write_scr_el3((scr | SCR_NS_BIT | SCR_RW_BIT) & ~SCR_HCE_BIT);
	isb();

	ret = msoc_enter_bl2(entry);

	*from_spsr = read_spsr_el3();
	*from_ns = (read_scr_el3() & SCR_NS_BIT) != 0U;

	write_scr_el3(scr);
	write_sctlr_el1(sctlr_el1);
	if (has_el2) {
		write_hcr_el2(hcr);
		write_cptr_el2(cptr);
		write_cnthctl_el2(cnthctl);
		write_cntvoff_el2(cntvoff);
		write_vpidr_el2(vpidr);
		write_vmpidr_el2(vmpidr);
	}
	isb();
	return ret;
}

/* Called by bl2_main() before it loads the images: BL2 comes first. */
void bl2_plat_preload_setup(void)
{
	const char *name;
	uintptr_t base;
	size_t size;
	u_register_t spsr;
	bool ns;
	uint64_t ret;
	int result = msoc_load_bl2_stage(&name, &base, &size);

	if (result != 0) {
		ERROR("SB: %s: cannot read the slot (%d)\n", name, result);
		plat_error_handler(result);
	}
	if (msoc_sb_verify_slot(name, base, size) != 0) {
		plat_error_handler(-EAUTH);
	}

	NOTICE("EPBL: Booting BL2\n");
	console_flush();

	ret = run_bl2(base, &spsr, &ns);
	if (ret != MSOC_SMC_BL2_DONE) {
		ERROR("EPBL: BL2 came back with SMC 0x%llx, expected 0x%llx\n",
		      (unsigned long long)ret, (unsigned long long)MSOC_SMC_BL2_DONE);
		plat_error_handler(-EINVAL);
	}
	NOTICE("EPBL: BL2 returned by SMC from %s EL%u\n", ns ? "non-secure" : "secure",
	       (unsigned int)GET_EL(spsr));
}
