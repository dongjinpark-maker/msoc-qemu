/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
/*
 * msoc_test: interface between the sample module and its test program.
 * Device node: /dev/msoc_test
 */
#ifndef MSOC_TEST_H
#define MSOC_TEST_H

#include <linux/ioctl.h>
#include <linux/types.h>

struct msoc_test_info {
	__u32 pro_id;		/* chip ID block, PRO_ID register */
	__u32 rst_stat;		/* PMU, RST_STAT register */
};

#define MSOC_TEST_IOC_MAGIC	'm'
/* read the two SoC registers */
#define MSOC_TEST_IOC_INFO	_IOR(MSOC_TEST_IOC_MAGIC, 1, struct msoc_test_info)
/* round trip: the value comes back incremented by one */
#define MSOC_TEST_IOC_PING	_IOWR(MSOC_TEST_IOC_MAGIC, 2, __u32)

#define MSOC_PRO_ID_EXPECTED	0xE9965000U	/* what the msoc machine's chip ID block returns */

#endif /* MSOC_TEST_H */
