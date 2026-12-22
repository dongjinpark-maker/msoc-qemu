/*
 * The boot stages' UFS driver: reads the boot logical unit. See msoc_ufs.c.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef MSOC_UFS_H
#define MSOC_UFS_H

#include <stddef.h>
#include <stdint.h>

/* The smallest thing that can be read: one block of the unit. Offsets and sizes too. */
#define MSOC_UFS_BLOCK_SIZE		U(4096)

/* Boot ROM: reset host and device, bring up the link, get the device ready. 0 or -errno. */
int msoc_ufs_init(void);

/* EPBL: go on with the link the boot ROM brought up, with descriptors in EPBL's memory. */
int msoc_ufs_take_over(void);

/* Read a part of the active boot unit straight to buf. */
int msoc_ufs_read_boot(uint64_t offset, uintptr_t buf, size_t size);

/* Stop the controller and give it to the non-secure world. */
void msoc_ufs_release(void);

#endif /* MSOC_UFS_H */
