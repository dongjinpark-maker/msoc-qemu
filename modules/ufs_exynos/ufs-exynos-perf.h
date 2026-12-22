/* SPDX-License-Identifier: GPL-2.0 */
/*
 * msoc: stand-in for the vendor's performance mode (ufs-exynos-perf*.c), which raises bus and
 * CPU clocks and the gear under load. There are no such clocks here: ufs->perf stays NULL and
 * the driver skips every call but the first.
 */
#ifndef _UFS_PERF_H_
#define _UFS_PERF_H_

#include <ufs/ufshcd.h>

typedef enum {
	UFS_PERF_OP_NONE = 0,
	UFS_PERF_OP_R,
	UFS_PERF_OP_W,
	UFS_PERF_OP_S,
	UFS_PERF_OP_MAX,
} ufs_perf_op;

static inline bool ufs_perf_init(void **data, struct ufs_hba *hba)
{
	*data = NULL;
	return true;
}
static inline void ufs_perf_exit(void *data) { }
static inline void ufs_perf_reset(void *data) { }
static inline void ufs_perf_resume(void *data) { }
static inline void ufs_perf_compl_update(void *data, struct ufshcd_lrb *lrbp) { }
static inline void ufs_perf_update(void *data, u32 chunk_size, struct ufshcd_lrb *lrbp,
				   ufs_perf_op op) { }

#endif /* _UFS_PERF_H_ */
