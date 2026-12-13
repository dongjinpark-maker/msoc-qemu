/* SPDX-License-Identifier: GPL-2.0 */
/*
 * msoc_trusty_test: interface of /dev/msoc_trusty_test, shared by the module and its
 * test program (apps/msoc_trusty_test).
 */
#ifndef MSOC_TRUSTY_TEST_H
#define MSOC_TRUSTY_TEST_H

#include <linux/ioctl.h>
#include <linux/types.h>

/*
 * Trusty's messages in an FF-A direct request (x3 of the request; the result comes back
 * in x3 of the response). From Trusty: trusty/kernel/lib/sm/include/lib/sm/smcall.h.
 */
#define TRUSTY_FFA_MSG_RUN_FASTCALL	0	/* x4: fastcall number, x5..x7: arguments */
#define TRUSTY_FFA_MSG_QUEUE_STDCALL	1	/* x4: stdcall number, x5..x7: arguments */
#define TRUSTY_FFA_MSG_GET_STDCALL_RET	2
#define TRUSTY_FFA_MSG_RUN_NOPCALL	3	/* x4..x6: arguments */
#define TRUSTY_FFA_MSG_IS_IDLE		4	/* 1: this CPU of Trusty has nothing to run */

/* Trusty's SMC numbers and errors used by the test (same file, and sm_err.h) */
#define SMC_SC_LOCKED_NOP		0x3c000001u
#define SMC_FC_GET_VERSION_STR		0xbc00000au
#define SMC_FC_API_VERSION		0xbc00000bu
#define SMC_FC_GET_SMP_MAX_CPUS		0xbc00000du
#define TRUSTY_API_VERSION_CURRENT	5
#define SM_ERR_NOT_SUPPORTED		(-8)
#define SM_ERR_CPU_IDLE			(-13)	/* the stdcall has not finished */

/* one direct request to Trusty, sent from the CPU the caller runs on */
struct msoc_trusty_test_msg {
	__u64 data[5];		/* in: x3..x7 of the request, out: x3..x7 of the response */
	__u32 cpu;		/* out: CPU the request was sent from */
	__u16 partition_id;	/* out */
	__u16 pad;
};

/* give Trusty the calling CPU once (FFA_RUN) */
struct msoc_trusty_test_run {
	__u32 cpu;		/* out: CPU that ran Trusty */
	__s32 ret;		/* out: result of FFA_RUN, 0 or a negative errno */
};

/* what the module did since it was loaded */
struct msoc_trusty_test_stats {
	__u64 sched_recv;	/* schedule receiver callbacks for Trusty */
	__u64 runs;		/* FFA_RUN calls made for them */
	__u64 run_errors;	/* ... that failed */
	__u64 other_cpu;	/* callbacks that named another CPU than the one they came on */
};

#define MSOC_TRUSTY_TEST_IOC_MAGIC	't'
#define MSOC_TRUSTY_TEST_IOC_SEND	_IOWR(MSOC_TRUSTY_TEST_IOC_MAGIC, 1, struct msoc_trusty_test_msg)
#define MSOC_TRUSTY_TEST_IOC_RUN	_IOR(MSOC_TRUSTY_TEST_IOC_MAGIC, 2, struct msoc_trusty_test_run)
#define MSOC_TRUSTY_TEST_IOC_STATS	_IOR(MSOC_TRUSTY_TEST_IOC_MAGIC, 3, struct msoc_trusty_test_stats)

#endif
