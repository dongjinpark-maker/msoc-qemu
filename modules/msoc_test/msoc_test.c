// SPDX-License-Identifier: GPL-2.0
/*
 * msoc_test: sample vendor module for the msoc QEMU machine.
 *
 * It shows the path a driver for one of the machine's SoC blocks takes: built out of tree
 * against the prebuilt GKI kernel, loaded on the running Android, reached from a user
 * program. The module maps two registers of the machine (machine/hw/arm/msoc.c) and offers
 * them, and a round-trip call, through /dev/msoc_test.
 *
 * The addresses are those of msoc; do not load it on another machine.
 */
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/uaccess.h>

#include "msoc_test.h"

#define MSOC_CHIPID_BASE	0x10000000UL	/* PRO_ID at offset 0 */
#define MSOC_PMU_BASE		0x14860000UL	/* PMU_ALIVE */
#define MSOC_PMU_RST_STAT	0x404

static void __iomem *chipid;
static void __iomem *pmu;

static long msoc_test_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *argp = (void __user *)arg;

	switch (cmd) {
	case MSOC_TEST_IOC_INFO: {
		struct msoc_test_info info = {
			.pro_id = readl(chipid),
			.rst_stat = readl(pmu + MSOC_PMU_RST_STAT),
		};

		return copy_to_user(argp, &info, sizeof(info)) ? -EFAULT : 0;
	}
	case MSOC_TEST_IOC_PING: {
		__u32 value;

		if (copy_from_user(&value, argp, sizeof(value)))
			return -EFAULT;
		value += 1;
		return copy_to_user(argp, &value, sizeof(value)) ? -EFAULT : 0;
	}
	default:
		return -ENOTTY;
	}
}

static const struct file_operations msoc_test_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = msoc_test_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};

static struct miscdevice msoc_test_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "msoc_test",
	.fops = &msoc_test_fops,
};

static int __init msoc_test_init(void)
{
	int ret;

	chipid = ioremap(MSOC_CHIPID_BASE, 0x1000);
	pmu = ioremap(MSOC_PMU_BASE, 0x1000);
	if (!chipid || !pmu) {
		ret = -ENOMEM;
		goto unmap;
	}
	ret = misc_register(&msoc_test_dev);
	if (ret)
		goto unmap;
	pr_info("msoc_test: loaded, pro_id 0x%08x, rst_stat 0x%08x\n", readl(chipid),
		readl(pmu + MSOC_PMU_RST_STAT));
	return 0;

unmap:
	if (pmu)
		iounmap(pmu);
	if (chipid)
		iounmap(chipid);
	return ret;
}

static void __exit msoc_test_exit(void)
{
	misc_deregister(&msoc_test_dev);
	iounmap(pmu);
	iounmap(chipid);
	pr_info("msoc_test: unloaded\n");
}

module_init(msoc_test_init);
module_exit(msoc_test_exit);

MODULE_DESCRIPTION("Sample module for the msoc QEMU machine");
MODULE_LICENSE("GPL");
