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
 * After BL2, EPBL starts the always-on sub-systems APM0 and ASM: it loads and checks the
 * ESCA firmware of each (subsys/esca), copies it to the sub-system's SRAM, releases the
 * core through the PMU and waits until the firmware has written its first log entry.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <errno.h>
#include <stdbool.h>
#include <string.h>

#include <platform_def.h>

#include <arch.h>
#include <arch_helpers.h>
#include <common/debug.h>
#include <drivers/console.h>
#include <lib/mmio.h>
#include <lib/xlat_tables/xlat_mmu_helpers.h>
#include <plat/common/platform.h>

#include <msoc_boot0.h>
#include <msoc_secure_boot.h>

/* C stack pointer of EPBL while BL2 runs (msoc_epbl_bl2.S) */
uint64_t msoc_epbl_sp;

uint64_t msoc_enter_bl2(uintptr_t entry);
int msoc_load_bl2_stage(const char **name, uintptr_t *base, size_t *size);
int msoc_load_esca_stage(unsigned int layer, const char **name, uintptr_t *base, size_t *size);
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

/*
 * The always-on sub-systems. Offsets into struct esca_framework at the start of the
 * firmware's shared data (modules/esca/include/soc/samsung/esca/fw_header/framework_v3.h;
 * subsys/esca/layout_check.h holds them in place): the firmware fills in where the write
 * index of its log is, then writes its first entry.
 */
#define ESCA_FW_LOG_BUF_FRONT		28U
#define ESCA_FW_BUILD_VERSION		45U
#define ESCA_FW_BUILD_VERSION_LEN	25U
#define ESCA_START_TIMEOUT_MS		2000U

static const struct {
	uintptr_t sram_base;
	size_t sram_size;
	uint32_t initdata;
	uintptr_t run_reg;
} esca_layers[] = {
	{ MSOC_APM0_SRAM_BASE, MSOC_APM0_SRAM_SIZE, MSOC_APM0_INITDATA,
	  MSOC_PMU_BASE + MSOC_APM0_CPU0_CONFIGURATION },
	{ MSOC_ASM_SRAM_BASE, MSOC_ASM_SRAM_SIZE, MSOC_ASM_INITDATA,
	  MSOC_PMU_BASE + MSOC_ASM_CPU0_CONFIGURATION },
};

static bool wait_for_reg(uintptr_t addr, uint32_t mask, uint32_t value, unsigned int ms)
{
	const uint64_t end = read_cntpct_el0() + (read_cntfrq_el0() / 1000U) * ms;

	while ((mmio_read_32(addr) & mask) != value) {
		if (read_cntpct_el0() > end) {
			return false;
		}
	}
	return true;
}

static bool esca_has_started(uintptr_t sram, uint32_t initdata, size_t sram_size)
{
	const uint32_t front = mmio_read_32(sram + initdata + ESCA_FW_LOG_BUF_FRONT);

	return (front != 0U) && (front <= sram_size - 4U) && (mmio_read_32(sram + front) != 0U);
}

static void start_esca_layer(unsigned int layer)
{
	const uintptr_t sram = esca_layers[layer].sram_base;
	const size_t sram_size = esca_layers[layer].sram_size;
	const uintptr_t run = esca_layers[layer].run_reg;
	char version[ESCA_FW_BUILD_VERSION_LEN + 1U];
	const char *name;
	uintptr_t base;
	size_t size, image_size;
	uint64_t end;
	int result = msoc_load_esca_stage(layer, &name, &base, &size);

	if (result != 0) {
		ERROR("SB: %s: cannot read the slot (%d)\n", name, result);
		plat_error_handler(result);
	}
	if (msoc_sb_verify_slot(name, base, size) != 0) {
		plat_error_handler(-EAUTH);
	}

	/* the core is in reset after a system reset; make sure before its memory changes */
	mmio_write_32(run, 0U);
	if (!wait_for_reg(run + MSOC_SUBSYS_CPU_STATUS, MSOC_SUBSYS_CPU_RUN, 0U, 100U)) {
		ERROR("EPBL: %s: the core does not go into reset\n", name);
		plat_error_handler(-EIO);
	}
	image_size = size - sizeof(struct msoc_sign_field);
	if (image_size > sram_size) {
		image_size = sram_size;		/* the rest of the slot is padding */
	}
	memset((void *)sram, 0, sram_size);
	memcpy((void *)sram, (const void *)base, image_size);
	flush_dcache_range(sram, sram_size);

	mmio_write_32(run, MSOC_SUBSYS_CPU_RUN);
	end = read_cntpct_el0() + (read_cntfrq_el0() / 1000U) * ESCA_START_TIMEOUT_MS;
	while (!esca_has_started(sram, esca_layers[layer].initdata, sram_size)) {
		if (read_cntpct_el0() > end) {
			ERROR("EPBL: %s: the firmware did not start (core running: %u)\n", name,
			      mmio_read_32(run + MSOC_SUBSYS_CPU_STATUS) & MSOC_SUBSYS_CPU_RUN);
			plat_error_handler(-ETIMEDOUT);
		}
	}
	memcpy(version, (const void *)(sram + esca_layers[layer].initdata + ESCA_FW_BUILD_VERSION),
	       ESCA_FW_BUILD_VERSION_LEN);
	version[ESCA_FW_BUILD_VERSION_LEN] = '\0';
	NOTICE("EPBL: %s: firmware '%s' is running\n", name, version);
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

	for (unsigned int layer = 0U; layer < ARRAY_SIZE(esca_layers); layer++) {
		start_esca_layer(layer);
	}
}
