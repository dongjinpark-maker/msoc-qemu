/* SPDX-License-Identifier: GPL-2.0 */
/*
 * msoc: stand-in for the vendor's system idle control. The CPUs of this machine have no
 * system idle state that UFS would have to keep them from.
 */
#ifndef MSOC_UFS_EXYNOS_CPUPM_H
#define MSOC_UFS_EXYNOS_CPUPM_H

static inline int exynos_get_idle_ip_index(const char *name, int io_cc) { return 0; }
static inline void exynos_update_ip_idle_status(int index, int idle) { }

#endif
