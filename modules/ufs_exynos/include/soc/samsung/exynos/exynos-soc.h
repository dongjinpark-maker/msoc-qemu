/* SPDX-License-Identifier: GPL-2.0 */
/* msoc: stand-in for the vendor's chip ID driver. The revision is what the machine's chip ID
 * register says: 0. */
#ifndef MSOC_UFS_EXYNOS_SOC_H
#define MSOC_UFS_EXYNOS_SOC_H

#include <linux/types.h>

struct exynos_chipid_info {
	u32 main_rev;
};
static const struct exynos_chipid_info exynos_soc_info = { .main_rev = 0 };

#endif
