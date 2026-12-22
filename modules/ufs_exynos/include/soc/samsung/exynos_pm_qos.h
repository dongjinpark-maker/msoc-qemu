/* SPDX-License-Identifier: GPL-2.0 */
/*
 * msoc: stand-in for the vendor's PM QoS on bus clocks. There are no bus clocks to vote on
 * here, so a request is only remembered.
 */
#ifndef MSOC_UFS_EXYNOS_PM_QOS_H
#define MSOC_UFS_EXYNOS_PM_QOS_H

#include <linux/types.h>

struct exynos_pm_qos_request {
	s32 value;
};

#define PM_QOS_DEVICE_THROUGHPUT	0

static inline void exynos_pm_qos_add_request(struct exynos_pm_qos_request *req, int cls, s32 v)
{
	req->value = v;
}
static inline void exynos_pm_qos_update_request(struct exynos_pm_qos_request *req, s32 v)
{
	req->value = v;
}
static inline void exynos_pm_qos_remove_request(struct exynos_pm_qos_request *req) { }

#endif
