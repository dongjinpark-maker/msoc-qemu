/* SPDX-License-Identifier: GPL-2.0 */
/* msoc: stand-in for the vendor's bus monitor, which this machine does not have. */
#ifndef MSOC_UFS_EXYNOS_ITMON_H
#define MSOC_UFS_EXYNOS_ITMON_H

#include <linux/notifier.h>

struct itmon_notifier {
	char *master;
	char *dest;
};
static inline void itmon_notifier_chain_register(struct notifier_block *n) { }

#endif
