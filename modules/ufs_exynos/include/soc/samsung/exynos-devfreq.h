/* SPDX-License-Identifier: GPL-2.0 */
/* msoc: stand-in, the bus clock of the vendor kernel's debug output. */
#ifndef MSOC_UFS_EXYNOS_DEVFREQ_H
#define MSOC_UFS_EXYNOS_DEVFREQ_H

static inline unsigned long exynos_devfreq_get_domain_freq(unsigned int devfreq_type)
{
	return 0;
}

#endif
