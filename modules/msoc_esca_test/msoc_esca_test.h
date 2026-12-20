/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
/*
 * msoc_esca_test: interface between the test module of the ESCA driver and its program.
 * Device node: /dev/msoc_esca_test
 */
#ifndef MSOC_ESCA_TEST_H
#define MSOC_ESCA_TEST_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define MSOC_ESCA_LAYER_PHY	0	/* APM0 */
#define MSOC_ESCA_LAYER_APP	1	/* ASM */

enum msoc_esca_test_op {
	/* @count loopback requests on the FRAMEWORK channel (answered by polling) */
	MSOC_ESCA_OP_LOOPBACK,
	/* a request on a real channel that answers with an interrupt */
	MSOC_ESCA_OP_IRQSYNC,
	/* @count messages of the firmware's own on a queued channel, each taken by a callback */
	MSOC_ESCA_OP_NOTIFY,
	/* a request on a queued channel: acknowledged, answered through the callback */
	MSOC_ESCA_OP_ASYNC,
};

struct msoc_esca_test_req {
	__u32 layer;		/* in */
	__u32 op;		/* in */
	__u32 count;		/* in */
	__u32 ok;		/* out: requests whose answer was right */
	__u32 fail;		/* out: wrong or missing answers */
	__s32 err;		/* out: first error of the driver, 0 if none */
	__u32 last[4];		/* out: words of the last answer */
	__u32 busy;		/* out: requests the firmware still holds on the channel */
	__u64 min_ns;		/* out: time of one request */
	__u64 max_ns;
	__u64 total_ns;
};

#define MSOC_ESCA_TEST_IOC_MAGIC	'e'
#define MSOC_ESCA_TEST_IOC_RUN		_IOWR(MSOC_ESCA_TEST_IOC_MAGIC, 1, struct msoc_esca_test_req)

#endif /* MSOC_ESCA_TEST_H */
