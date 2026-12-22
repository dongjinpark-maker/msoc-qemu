/* SPDX-License-Identifier: GPL-2.0 */
/* msoc: stand-in for the vendor's PMU_ALIVE access functions, in msoc_compat.c. */
#ifndef MSOC_UFS_EXYNOS_PMU_IF_H
#define MSOC_UFS_EXYNOS_PMU_IF_H

int exynos_pmu_read(unsigned int offset, unsigned int *val);
int exynos_pmu_write(unsigned int offset, unsigned int val);
int exynos_pmu_update(unsigned int offset, unsigned int mask, unsigned int val);

#endif
