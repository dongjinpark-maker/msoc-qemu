// SPDX-License-Identifier: GPL-2.0
/*
 * msoc_trusty_test: FF-A client driver for Trusty running as a secure partition.
 *
 * Not the Trusty driver: it has no IPC and no memory sharing. It does the two things a
 * normal-world client of this Trusty needs first, and lets a user program check them
 * through /dev/msoc_trusty_test:
 *
 *   - direct requests (Trusty's fastcall, stdcall and nopcall messages). A request goes to
 *     Trusty's execution context of the CPU it is sent from.
 *   - giving Trusty the CPU. Trusty only runs its threads when the normal world lets it
 *     (FFA_RUN). When Trusty has something to run, the partition manager raises the
 *     schedule receiver interrupt; the arm_ffa driver then calls back with the CPU that
 *     is wanted, and this driver runs Trusty on that CPU until Trusty is idle.
 *
 *   program -- ioctl --> this driver -- arm_ffa --> SMC --> pKVM (relays) --> SPMD (EL3)
 *           --> SPMC (Hafnium, S-EL2) --> Trusty (S-EL1), and the response back.
 */
#include <linux/arm_ffa.h>
#include <linux/atomic.h>
#include <linux/cpumask.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/percpu.h>
#include <linux/smp.h>
#include <linux/uaccess.h>
#include <linux/uuid.h>
#include <linux/workqueue.h>

#include "msoc_trusty_test.h"

static struct ffa_device *trusty;
static DEFINE_MUTEX(trusty_lock);		/* guards the pointer against removal */

static DEFINE_PER_CPU(struct work_struct, run_work);
static atomic64_t n_sched_recv, n_runs, n_run_errors, n_other_cpu;

/*
 * Runs on the CPU it was queued for. FFA_RUN comes back when Trusty waits again, and also
 * when a normal-world interrupt took the CPU away from a Trusty thread; in that case
 * Trusty is not idle and wants the CPU again.
 */
static void msoc_trusty_test_run_work(struct work_struct *work)
{
	struct ffa_device *dev = trusty;
	struct ffa_send_direct_data d = { .data0 = TRUSTY_FFA_MSG_IS_IDLE };
	unsigned int cpu = smp_processor_id();

	if (!dev)
		return;
	atomic64_inc(&n_runs);
	if (dev->ops->cpu_ops->run(dev, cpu)) {
		atomic64_inc(&n_run_errors);
		return;
	}
	if (!dev->ops->msg_ops->sync_send_receive(dev, &d) && d.data0 == 0)
		schedule_work_on(cpu, work);
}

/* from the arm_ffa driver's work after a schedule receiver interrupt, on any CPU */
static void msoc_trusty_test_sched_recv(u16 vcpu, bool is_per_vcpu, void *data)
{
	atomic64_inc(&n_sched_recv);
	if (vcpu >= nr_cpu_ids || !cpu_online(vcpu))
		return;
	if (vcpu != raw_smp_processor_id())
		atomic64_inc(&n_other_cpu);
	schedule_work_on(vcpu, per_cpu_ptr(&run_work, vcpu));
}

static long msoc_trusty_test_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *argp = (void __user *)arg;
	union {
		struct msoc_trusty_test_msg msg;
		struct msoc_trusty_test_run run;
		struct msoc_trusty_test_stats stats;
	} u = {};
	struct ffa_send_direct_data d;
	long ret = 0;

	if (_IOC_TYPE(cmd) != MSOC_TRUSTY_TEST_IOC_MAGIC || _IOC_SIZE(cmd) > sizeof(u))
		return -ENOTTY;
	if ((_IOC_DIR(cmd) & _IOC_WRITE) && copy_from_user(&u, argp, _IOC_SIZE(cmd)))
		return -EFAULT;

	mutex_lock(&trusty_lock);
	if (!trusty) {
		ret = -ENODEV;
	} else if (cmd == MSOC_TRUSTY_TEST_IOC_SEND) {
		d = (struct ffa_send_direct_data){
			.data0 = u.msg.data[0], .data1 = u.msg.data[1], .data2 = u.msg.data[2],
			.data3 = u.msg.data[3], .data4 = u.msg.data[4],
		};
		/* the caller pins itself to a CPU if it matters which context answers */
		u.msg.cpu = raw_smp_processor_id();
		ret = trusty->ops->msg_ops->sync_send_receive(trusty, &d);
		u.msg.data[0] = d.data0;
		u.msg.data[1] = d.data1;
		u.msg.data[2] = d.data2;
		u.msg.data[3] = d.data3;
		u.msg.data[4] = d.data4;
		u.msg.partition_id = trusty->vm_id;
	} else if (cmd == MSOC_TRUSTY_TEST_IOC_RUN) {
		u.run.cpu = get_cpu();
		u.run.ret = trusty->ops->cpu_ops->run(trusty, u.run.cpu);
		put_cpu();
	} else if (cmd == MSOC_TRUSTY_TEST_IOC_STATS) {
		u.stats.sched_recv = atomic64_read(&n_sched_recv);
		u.stats.runs = atomic64_read(&n_runs);
		u.stats.run_errors = atomic64_read(&n_run_errors);
		u.stats.other_cpu = atomic64_read(&n_other_cpu);
	} else {
		ret = -ENOTTY;
	}
	mutex_unlock(&trusty_lock);
	if (ret)
		return ret;

	return copy_to_user(argp, &u, _IOC_SIZE(cmd)) ? -EFAULT : 0;
}

static const struct file_operations msoc_trusty_test_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = msoc_trusty_test_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};

static struct miscdevice msoc_trusty_test_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "msoc_trusty_test",
	.fops = &msoc_trusty_test_fops,
};

static int msoc_trusty_test_probe(struct ffa_device *ffa_dev)
{
	int cpu, ret;

	for_each_possible_cpu(cpu)
		INIT_WORK(per_cpu_ptr(&run_work, cpu), msoc_trusty_test_run_work);

	mutex_lock(&trusty_lock);
	trusty = ffa_dev;
	mutex_unlock(&trusty_lock);

	/* without notifications in the FF-A driver this fails; the test program then reports it */
	ret = ffa_dev->ops->notifier_ops->sched_recv_cb_register(ffa_dev,
								 msoc_trusty_test_sched_recv, NULL);
	if (ret)
		dev_info(&ffa_dev->dev, "msoc_trusty_test: no schedule receiver callback (%d)\n",
			 ret);

	ret = misc_register(&msoc_trusty_test_dev);
	if (ret) {
		ffa_dev->ops->notifier_ops->sched_recv_cb_unregister(ffa_dev);
		for_each_possible_cpu(cpu)
			cancel_work_sync(per_cpu_ptr(&run_work, cpu));
		mutex_lock(&trusty_lock);
		trusty = NULL;
		mutex_unlock(&trusty_lock);
		return ret;
	}
	dev_info(&ffa_dev->dev, "msoc_trusty_test: bound to partition 0x%04x\n", ffa_dev->vm_id);
	return 0;
}

static void msoc_trusty_test_remove(struct ffa_device *ffa_dev)
{
	int cpu;

	misc_deregister(&msoc_trusty_test_dev);
	ffa_dev->ops->notifier_ops->sched_recv_cb_unregister(ffa_dev);
	for_each_possible_cpu(cpu)
		cancel_work_sync(per_cpu_ptr(&run_work, cpu));
	mutex_lock(&trusty_lock);
	trusty = NULL;
	mutex_unlock(&trusty_lock);
}

/* 40ee25f0-a2bc-304c-8c4c-a173c57d8af1: Trusty's UUID (trusty/project/msoc-hafnium/trusty.dts) */
static const struct ffa_device_id msoc_trusty_test_ids[] = {
	{ UUID_INIT(0x40ee25f0, 0xa2bc, 0x304c, 0x8c, 0x4c, 0xa1, 0x73, 0xc5, 0x7d, 0x8a, 0xf1) },
	{}
};
MODULE_DEVICE_TABLE(ffa, msoc_trusty_test_ids);

static struct ffa_driver msoc_trusty_test_driver = {
	.name = "msoc_trusty_test",
	.probe = msoc_trusty_test_probe,
	.remove = msoc_trusty_test_remove,
	.id_table = msoc_trusty_test_ids,
};
module_ffa_driver(msoc_trusty_test_driver);

MODULE_DESCRIPTION("FF-A client of Trusty as a secure partition, for tests");
MODULE_LICENSE("GPL");
