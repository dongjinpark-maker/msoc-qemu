// SPDX-License-Identifier: GPL-2.0
/* msoc: what the UFS driver takes from other vendor drivers, reduced to what it needs here. */
#include <linux/io.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <soc/samsung/exynos-pmu-if.h>

#define PMU_ALIVE_BASE	0x14860000	/* as in the device tree of the Exynos 2600 */
#define PMU_ALIVE_REGS	0x4000

static DEFINE_MUTEX(pmu_lock);
static void __iomem *pmu_base;

static int pmu_map(unsigned int offset)
{
	if (offset >= PMU_ALIVE_REGS || offset % 4)
		return -EINVAL;
	if (!pmu_base)
		pmu_base = ioremap(PMU_ALIVE_BASE, PMU_ALIVE_REGS);
	return pmu_base ? 0 : -ENOMEM;
}

int exynos_pmu_read(unsigned int offset, unsigned int *val)
{
	int ret;

	mutex_lock(&pmu_lock);
	ret = pmu_map(offset);
	*val = ret ? 0 : readl(pmu_base + offset);
	mutex_unlock(&pmu_lock);
	return ret;
}

int exynos_pmu_update(unsigned int offset, unsigned int mask, unsigned int val)
{
	int ret;

	mutex_lock(&pmu_lock);
	ret = pmu_map(offset);
	if (!ret && mask)
		writel((readl(pmu_base + offset) & ~mask) | (val & mask), pmu_base + offset);
	mutex_unlock(&pmu_lock);
	return ret;
}

int exynos_pmu_write(unsigned int offset, unsigned int val)
{
	return exynos_pmu_update(offset, ~0U, val);
}
