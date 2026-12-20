/*
 * CPU topology of the msoc machine for PSCI.
 *
 * The CPUs have the affinity values of the Exynos 2600 device tree: CPU n is 0x<n>00, the
 * core number in affinity level 1 and nothing in level 0. Without the MT bit, which QEMU's
 * CPUs do not set, that reads as one core in each of eight clusters, and that is how the
 * power domain tree is laid out here. plat/qemu/common/topology.c has room for two
 * clusters only.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <arch.h>
#include <platform_def.h>
#include <plat/common/platform.h>

#include "qemu_private.h"

/* number of clusters, then the number of cores of each */
static const unsigned char power_domain_tree_desc[1 + PLATFORM_CLUSTER_COUNT] = {
	PLATFORM_CLUSTER_COUNT,
	[1 ... PLATFORM_CLUSTER_COUNT] = PLATFORM_MAX_CPUS_PER_CLUSTER,
};

const unsigned char *plat_get_power_domain_tree_desc(void)
{
	return power_domain_tree_desc;
}

/* MPIDR to linear index, -1 for a CPU the machine does not have. */
int plat_core_pos_by_mpidr(u_register_t mpidr)
{
	unsigned int cluster_id, cpu_id;

	mpidr &= MPIDR_AFFINITY_MASK;
	if (mpidr & ~(MPIDR_CLUSTER_MASK | MPIDR_CPU_MASK))
		return -1;

	cluster_id = (mpidr >> MPIDR_AFF1_SHIFT) & MPIDR_AFFLVL_MASK;
	cpu_id = (mpidr >> MPIDR_AFF0_SHIFT) & MPIDR_AFFLVL_MASK;

	if (cluster_id >= PLATFORM_CLUSTER_COUNT)
		return -1;

	if (cpu_id >= PLATFORM_MAX_CPUS_PER_CLUSTER)
		return -1;

	return plat_qemu_calc_core_pos(mpidr);
}
