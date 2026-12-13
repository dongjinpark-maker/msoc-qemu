/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
/*
 * msoc_ffa_test: interface between the FF-A client module and its test program.
 * Device node: /dev/msoc_ffa_test (present once the test partition was found on the bus)
 */
#ifndef MSOC_FFA_TEST_H
#define MSOC_FFA_TEST_H

#include <linux/ioctl.h>
#include <linux/types.h>

struct msoc_ffa_test_msg {
	__u64 value;		/* in: value sent in a direct request */
	__u64 reply;		/* out: the partition's answer (value + 1) */
	__u64 count;		/* out: requests the partition has answered */
	__u32 partition_id;	/* out: FF-A id of the partition */
	__u32 pad;
};

/*
 * The two tests below run as a sequence of steps in the module. Every step reports its
 * own result: 0, a negative value, or MSOC_FFA_TEST_NOT_RUN when an earlier step failed.
 * Steps done by the kernel's FF-A driver report a negative errno; steps done by the
 * partition report its status (negative FF-A error code, or below -99 for its own).
 */
#define MSOC_FFA_TEST_NOT_RUN	1

/* share memory with the partition, let it read and write the memory, take it back */
struct msoc_ffa_test_mem {
	__u32 pages;		/* in: 1..64 pages of 4 KiB; more than one are shared as two ranges */
	__u32 ranges;		/* out: address ranges the partition saw */
	__u64 handle;		/* out: handle of the share */
	__u64 sp_pages;		/* out: pages the partition retrieved */
	__u64 sum_sent;		/* out: sum of the bytes the kernel put into the memory */
	__u64 sum_seen;		/* out: sum of the bytes the partition read */
	__s32 share;		/* kernel: FFA_MEM_SHARE */
	__s32 retrieve;		/* partition: FFA_MEM_RETRIEVE_REQ and mapping */
	__s32 access;		/* partition: read every byte, then write a pattern */
	__s32 early_reclaim;	/* kernel: FFA_MEM_RECLAIM while the partition holds the memory; must fail */
	__s32 relinquish;	/* partition: FFA_MEM_RELINQUISH */
	__s32 reclaim;		/* kernel: FFA_MEM_RECLAIM */
	__u32 fill_ok;		/* out: 1 if the memory then holds the partition's pattern */
	__u32 pad;
};

/* notifications in both directions */
struct msoc_ffa_test_notify {
	__u64 sent_bitmap;	/* out: the notification the kernel sent, as a bitmap */
	__u64 sp_bitmap;	/* out: notifications the partition reported afterwards */
	__s32 bind;		/* partition: allow the kernel's notification (FFA_NOTIFICATION_BIND) */
	__s32 send;		/* kernel: FFA_NOTIFICATION_SET */
	__u32 sched_recv;	/* out: times the kernel was asked to run the partition (schedule receiver interrupt) */
	__u32 sp_runs;		/* out: times the partition was run for its notifications (FFA_RUN) */
	__u32 sp_npi;		/* out: notification pending interrupts the partition took */
	__s32 request;		/* kernel: register for the partition's notification (binds it) */
	__s32 sp_set;		/* partition: FFA_NOTIFICATION_SET */
	__s32 received;		/* kernel: the callback ran with that notification; -ETIMEDOUT if not */
};

#define MSOC_FFA_TEST_IOC_MAGIC	'f'
/* one FFA_MSG_SEND_DIRECT_REQ to the test partition and its response */
#define MSOC_FFA_TEST_IOC_SEND		_IOWR(MSOC_FFA_TEST_IOC_MAGIC, 1, struct msoc_ffa_test_msg)
#define MSOC_FFA_TEST_IOC_MEM		_IOWR(MSOC_FFA_TEST_IOC_MAGIC, 2, struct msoc_ffa_test_mem)
#define MSOC_FFA_TEST_IOC_NOTIFY	_IOWR(MSOC_FFA_TEST_IOC_MAGIC, 3, struct msoc_ffa_test_notify)

#endif /* MSOC_FFA_TEST_H */
