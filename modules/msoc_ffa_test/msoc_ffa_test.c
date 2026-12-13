// SPDX-License-Identifier: GPL-2.0
/*
 * msoc_ffa_test: FF-A client driver for the msoc test partition (secure/testsp).
 *
 * The arm_ffa driver puts one device per secure partition on the arm_ffa bus. This driver
 * binds to the test partition by its UUID and drives it for a user program through
 * /dev/msoc_ffa_test: direct requests, memory sharing and notifications.
 *
 *   program -- ioctl --> this driver -- arm_ffa --> SMC --> pKVM (relays) --> SPMD (EL3)
 *           --> SPMC (Hafnium, S-EL2) --> partition (S-EL1), and the response back.
 */
#include <linux/arm_ffa.h>
#include <linux/atomic.h>
#include <linux/bits.h>
#include <linux/completion.h>
#include <linux/fs.h>
#include <linux/gfp.h>
#include <linux/jiffies.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/scatterlist.h>
#include <linux/uaccess.h>
#include <linux/uuid.h>

#include "msoc_ffa_test.h"
#include "testsp_proto.h"

#define FILL_SEED	0x5a
#define NOTIFY_WAIT_MS	2000

static struct ffa_device *partition;
static DEFINE_MUTEX(partition_lock);		/* one request or test at a time */

static DECLARE_COMPLETION(sched_recv_done);
static atomic_t sched_recv_calls;
static DECLARE_COMPLETION(notified);
static int notified_id;

/* one direct request; 0 if the partition answered, then d holds its status and results */
static int testsp_call(u64 cmd, u64 arg, struct ffa_send_direct_data *d)
{
	*d = (struct ffa_send_direct_data){ .data0 = cmd, .data1 = arg };
	return partition->ops->msg_ops->sync_send_receive(partition, d);
}

static long test_send(struct msoc_ffa_test_msg *m)
{
	struct ffa_send_direct_data d;
	int ret;

	ret = testsp_call(TESTSP_CMD_ECHO, m->value, &d);
	if (ret)
		return ret;
	if (d.data0)
		return -EIO;
	m->reply = d.data1;
	m->count = d.data2;
	m->partition_id = partition->vm_id;
	return 0;
}

static long test_mem(struct msoc_ffa_test_mem *t)
{
	struct ffa_mem_region_attributes attr = {
		.receiver = partition->vm_id,
		.attrs = FFA_MEM_RW,
	};
	struct ffa_mem_ops_args args = { .use_txbuf = true, .attrs = &attr, .nattrs = 1 };
	const struct ffa_mem_ops *mem = partition->ops->mem_ops;
	struct ffa_send_direct_data d;
	struct scatterlist sg[2];
	size_t len[2], n, k;
	u8 *buf[2] = {};
	bool shared = false;
	int i, nbuf, ret = 0;

	BUILD_BUG_ON(PAGE_SIZE != FFA_PAGE_SIZE);
	if (t->pages < 1 || t->pages > 64)
		return -EINVAL;
	t->share = t->retrieve = t->access = t->early_reclaim = MSOC_FFA_TEST_NOT_RUN;
	t->relinquish = t->reclaim = MSOC_FFA_TEST_NOT_RUN;
	t->ranges = 0;
	t->handle = t->sp_pages = t->sum_sent = t->sum_seen = 0;
	t->fill_ok = 0;

	/* two allocations, so that the share has two address ranges */
	len[0] = (t->pages - t->pages / 2) * PAGE_SIZE;
	len[1] = (t->pages / 2) * PAGE_SIZE;
	nbuf = len[1] ? 2 : 1;
	sg_init_table(sg, nbuf);
	for (i = 0, n = 0; i < nbuf; i++) {
		buf[i] = alloc_pages_exact(len[i], GFP_KERNEL);
		if (!buf[i]) {
			ret = -ENOMEM;
			goto out_free;
		}
		for (k = 0; k < len[i]; k++, n++) {
			buf[i][k] = (u8)(7 * n + 1);
			t->sum_sent += buf[i][k];
		}
		sg_set_buf(&sg[i], buf[i], len[i]);
	}

	args.sg = sg;
	t->share = mem->memory_share(&args);
	if (t->share)
		goto out_free;
	shared = true;
	t->handle = args.g_handle;

	ret = testsp_call(TESTSP_CMD_MEM_RETRIEVE, t->handle, &d);
	if (ret)
		goto out_reclaim;
	t->retrieve = (s32)d.data0;
	if (!t->retrieve) {
		t->sp_pages = d.data1;
		t->ranges = d.data2;

		ret = testsp_call(TESTSP_CMD_MEM_SUM_FILL, FILL_SEED, &d);
		if (!ret) {
			t->access = (s32)d.data0;
			t->sum_seen = d.data1;
		}

		/* the owner cannot have the memory back while the partition holds it */
		t->early_reclaim = mem->memory_reclaim(t->handle, 0);
		if (!t->early_reclaim)
			shared = false;

		ret = testsp_call(TESTSP_CMD_MEM_RELINQUISH, 0, &d);
		if (!ret)
			t->relinquish = (s32)d.data0;
	}

out_reclaim:
	if (shared) {
		t->reclaim = mem->memory_reclaim(t->handle, 0);
		if (!t->reclaim)
			shared = false;
	}
	if (!t->access) {
		t->fill_ok = 1;
		for (i = 0, n = 0; i < nbuf; i++)
			for (k = 0; k < len[i]; k++, n++)
				if (buf[i][k] != TESTSP_FILL_BYTE(FILL_SEED, n))
					t->fill_ok = 0;
	}

out_free:
	if (shared) {
		/* still shared with the secure world: the pages must not be reused */
		pr_warn("msoc_ffa_test: share %#llx not reclaimed, its pages are not freed\n",
			t->handle);
		return ret;
	}
	for (i = 0; i < nbuf; i++)
		if (buf[i])
			free_pages_exact(buf[i], len[i]);
	return ret;
}

/*
 * The partition manager tells the kernel, with the schedule receiver interrupt, that the
 * partition has notifications waiting. The partition only sees them when it runs.
 */
static void msoc_ffa_test_sched_recv(u16 vcpu, bool is_per_vcpu, void *data)
{
	struct ffa_device *ffa_dev = data;

	atomic_inc(&sched_recv_calls);
	ffa_dev->ops->cpu_ops->run(ffa_dev, vcpu);
	complete(&sched_recv_done);
}

static void msoc_ffa_test_notified(int notify_id, void *data)
{
	notified_id = notify_id;
	complete(&notified);
}

static long test_notify(struct msoc_ffa_test_notify *t)
{
	const struct ffa_notifier_ops *nops = partition->ops->notifier_ops;
	struct ffa_send_direct_data d;
	int ret;

	t->sent_bitmap = BIT_ULL(TESTSP_NOTIF_TO_PARTITION);
	t->sp_bitmap = 0;
	t->bind = t->send = t->request = t->sp_set = t->received = MSOC_FFA_TEST_NOT_RUN;
	t->sched_recv = t->sp_runs = t->sp_npi = 0;

	/* kernel to partition; the first request empties what the partition has collected */
	ret = testsp_call(TESTSP_CMD_NOTIF_STATE, 0, &d);
	if (ret)
		return ret;
	ret = testsp_call(TESTSP_CMD_NOTIF_BIND, t->sent_bitmap, &d);
	if (ret)
		return ret;
	t->bind = (s32)d.data0;
	if (!t->bind) {
		atomic_set(&sched_recv_calls, 0);
		reinit_completion(&sched_recv_done);
		t->send = nops->notify_send(partition, TESTSP_NOTIF_TO_PARTITION, false, 0);
	}
	if (!t->send) {
		wait_for_completion_timeout(&sched_recv_done, msecs_to_jiffies(NOTIFY_WAIT_MS));
		t->sched_recv = atomic_read(&sched_recv_calls);
		ret = testsp_call(TESTSP_CMD_NOTIF_STATE, 0, &d);
		if (ret)
			return ret;
		t->sp_bitmap = d.data1;
		t->sp_runs = d.data2;
		t->sp_npi = d.data3;
	}

	/* partition to kernel */
	notified_id = -1;
	reinit_completion(&notified);
	t->request = nops->notify_request(partition, false, msoc_ffa_test_notified, NULL,
					  TESTSP_NOTIF_FROM_PARTITION);
	if (t->request)
		return 0;
	ret = testsp_call(TESTSP_CMD_NOTIF_SET, BIT_ULL(TESTSP_NOTIF_FROM_PARTITION), &d);
	if (!ret)
		t->sp_set = (s32)d.data0;
	if (!t->sp_set) {
		if (!wait_for_completion_timeout(&notified, msecs_to_jiffies(NOTIFY_WAIT_MS)))
			t->received = -ETIMEDOUT;
		else
			t->received = notified_id == TESTSP_NOTIF_FROM_PARTITION ? 0 : -EBADMSG;
	}
	nops->notify_relinquish(partition, TESTSP_NOTIF_FROM_PARTITION);
	return ret;
}

static long msoc_ffa_test_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *argp = (void __user *)arg;
	union {
		struct msoc_ffa_test_msg msg;
		struct msoc_ffa_test_mem mem;
		struct msoc_ffa_test_notify notify;
	} u;
	long ret;

	if (_IOC_TYPE(cmd) != MSOC_FFA_TEST_IOC_MAGIC || _IOC_SIZE(cmd) > sizeof(u))
		return -ENOTTY;
	if (copy_from_user(&u, argp, _IOC_SIZE(cmd)))
		return -EFAULT;

	mutex_lock(&partition_lock);
	if (!partition)
		ret = -ENODEV;
	else if (cmd == MSOC_FFA_TEST_IOC_SEND)
		ret = test_send(&u.msg);
	else if (cmd == MSOC_FFA_TEST_IOC_MEM)
		ret = test_mem(&u.mem);
	else if (cmd == MSOC_FFA_TEST_IOC_NOTIFY)
		ret = test_notify(&u.notify);
	else
		ret = -ENOTTY;
	mutex_unlock(&partition_lock);
	if (ret)
		return ret;

	return copy_to_user(argp, &u, _IOC_SIZE(cmd)) ? -EFAULT : 0;
}

static const struct file_operations msoc_ffa_test_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = msoc_ffa_test_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};

static struct miscdevice msoc_ffa_test_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "msoc_ffa_test",
	.fops = &msoc_ffa_test_fops,
};

static int msoc_ffa_test_probe(struct ffa_device *ffa_dev)
{
	int ret;

	/* without notifications in the FF-A driver this fails; the notification test then reports it */
	ret = ffa_dev->ops->notifier_ops->sched_recv_cb_register(ffa_dev, msoc_ffa_test_sched_recv,
								 ffa_dev);
	if (ret)
		dev_info(&ffa_dev->dev, "msoc_ffa_test: no schedule receiver callback (%d)\n", ret);

	mutex_lock(&partition_lock);
	partition = ffa_dev;
	mutex_unlock(&partition_lock);
	ret = misc_register(&msoc_ffa_test_dev);
	if (ret) {
		mutex_lock(&partition_lock);
		partition = NULL;
		mutex_unlock(&partition_lock);
		ffa_dev->ops->notifier_ops->sched_recv_cb_unregister(ffa_dev);
		return ret;
	}
	dev_info(&ffa_dev->dev, "msoc_ffa_test: bound to partition 0x%04x\n", ffa_dev->vm_id);
	return 0;
}

static void msoc_ffa_test_remove(struct ffa_device *ffa_dev)
{
	misc_deregister(&msoc_ffa_test_dev);
	mutex_lock(&partition_lock);
	partition = NULL;
	mutex_unlock(&partition_lock);
	ffa_dev->ops->notifier_ops->sched_recv_cb_unregister(ffa_dev);
}

/* b9eedc68-1cd4-4df4-8ba1-7daf7303ef56: the UUID in secure/testsp/testsp.dts */
static const struct ffa_device_id msoc_ffa_test_ids[] = {
	{ UUID_INIT(0xb9eedc68, 0x1cd4, 0x4df4, 0x8b, 0xa1, 0x7d, 0xaf, 0x73, 0x03, 0xef, 0x56) },
	{}
};
MODULE_DEVICE_TABLE(ffa, msoc_ffa_test_ids);

static struct ffa_driver msoc_ffa_test_driver = {
	.name = "msoc_ffa_test",
	.probe = msoc_ffa_test_probe,
	.remove = msoc_ffa_test_remove,
	.id_table = msoc_ffa_test_ids,
};
module_ffa_driver(msoc_ffa_test_driver);

MODULE_DESCRIPTION("FF-A client of the msoc test partition");
MODULE_LICENSE("GPL");
