/*
 * UFS for the bootloader. See ufs.c.
 */
#pragma once

#include <lk/compiler.h>
#include <stdint.h>
#include <sys/types.h>

__BEGIN_CDECLS

/*
 * Bring up the Exynos UFS host controller whose HCI registers are at base (virtual address),
 * the link and the device, and register every logical unit that is not a boot unit as the
 * block device "ufs<unit number>".
 */
status_t ufs_init(vaddr_t base);

/* Write back the device's cache and stop the controller. No more transfers after this. */
void ufs_stop(void);

__END_CDECLS
