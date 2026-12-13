/*
 * Reboot mode: why the previous OS asked for a reboot.
 *
 * The values and function names are those of the Exynos850 LK (target/bootinfo.h), where
 * the mode sits in a PMU register that survives reset. The QEMU "virt" machine has no such
 * register and Android on Cuttlefish passes the request in the misc partition (the
 * bootloader control block), so the mode is derived from that.
 */
#pragma once

#include <lk/compiler.h>

#define REBOOT_MODE_NORMAL          0
#define REBOOT_MODE_RECOVERY        1
#define REBOOT_MODE_FACTORY         2
#define REBOOT_MODE_FASTBOOT        3   /* stay in the bootloader's fastboot */
#define REBOOT_MODE_CHARGER         4
#define REBOOT_MODE_FASTBOOT_USER   5   /* userspace fastboot (fastbootd) */

__BEGIN_CDECLS

unsigned int get_reboot_mode(void);

/*
 * Writes the request for the next boot to the misc partition. Mode 0 clears a pending
 * "stay in fastboot" request and leaves requests of recovery and fastbootd alone, because
 * those clear their own.
 */
void set_reboot_mode(unsigned int mode);

int is_recovery_reboot_mode(void);
int is_fastbootd_reboot_mode(void);

/* Exynos: 0 when started over USB by the ROM. Always 1 here. */
int is_first_boot(void);

__END_CDECLS
