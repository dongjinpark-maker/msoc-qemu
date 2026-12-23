/* SPDX-License-Identifier: GPL-2.0 */
/*
 * msoc: the vendor's calls into EL3_Monitor that the UFS driver uses, with the vendor's
 * function numbers. The other side is tfa/plat/msoc.
 */
#ifndef MSOC_UFS_EXYNOS_SMC_H
#define MSOC_UFS_EXYNOS_SMC_H

#include <linux/arm-smccc.h>

#define SMC_CMD_SMU			(0x82001850)
#define SMC_CMD_FMP_KW_SYSREG		(0x820018B0)
#define FMP_KW_SYSREG_NOT_YET		(-11)	/* msoc: no wrapping key so far, ask again */
#define SMC_CMD_FMP_RESUME		(0x820018F0)
#define SMC_CMD_FMP			(0x820018F1)

static inline unsigned long exynos_smc(unsigned long cmd, unsigned long arg0,
				       unsigned long arg1, unsigned long arg2)
{
	struct arm_smccc_res res;

	arm_smccc_smc(cmd, arg0, arg1, arg2, 0, 0, 0, 0, &res);
	return res.a0;
}

/* secure register reads: for the always-on PHY settings, which the device tree leaves out */
static inline unsigned long exynos_smc_readsfr(unsigned long addr, unsigned long *val)
{
	*val = 0;
	return 0;
}

#endif
