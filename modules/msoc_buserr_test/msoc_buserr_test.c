// SPDX-License-Identifier: GPL-2.0
/*
 * msoc_buserr_test: makes one access to an address of the machine where nothing is, to
 * see how the kernel takes the bus error. For scripts/serror_test.sh; the kernel is
 * expected to panic, so do not load it on a device that is to stay up.
 *
 *   op=store     write through a Device mapping (ioremap)
 *   op=load      read through a Device mapping
 *   op=load_wb   read through a Write-Back Normal mapping (memremap)
 */
#include <linux/io.h>
#include <linux/module.h>

#define NOTHING		0x43000000UL	/* no device, no RAM: the bus answers with a decode error */

static char *op = "";
module_param(op, charp, 0);

static int __init msoc_buserr_test_init(void)
{
	void __iomem *dev;
	u32 *wb, v = 0;

	if (!strcmp(op, "store") || !strcmp(op, "load")) {
		dev = ioremap(NOTHING, PAGE_SIZE);
		if (!dev)
			return -ENOMEM;
		pr_info("msoc_buserr_test: %s, Device memory\n", op);
		if (op[0] == 's')
			writel(0x12345678, dev);
		else
			v = readl(dev);
		iounmap(dev);
	} else if (!strcmp(op, "load_wb")) {
		wb = memremap(NOTHING, PAGE_SIZE, MEMREMAP_WB);
		if (!wb)
			return -ENOMEM;
		pr_info("msoc_buserr_test: load, Write-Back Normal memory\n");
		v = READ_ONCE(*wb);
		memunmap(wb);
	} else {
		return -EINVAL;
	}
	/* reached only when the bus error was not reported, or the SError is still masked */
	pr_info("msoc_buserr_test: the access returned, value 0x%08x\n", v);
	return 0;
}
module_init(msoc_buserr_test_init);

static void __exit msoc_buserr_test_exit(void)
{
}
module_exit(msoc_buserr_test_exit);

MODULE_DESCRIPTION("One access to an address where nothing is");
MODULE_LICENSE("GPL");
