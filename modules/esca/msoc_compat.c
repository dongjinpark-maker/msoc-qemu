// SPDX-License-Identifier: GPL-2.0
/*
 * msoc: what the ESCA driver takes from other vendor drivers (debug snapshot, reboot),
 * reduced to what it needs on this machine.
 */
#include <linux/atomic.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/notifier.h>
#include <linux/panic.h>
#include <linux/reboot.h>
#include <linux/reset/exynos/exynos-reset.h>
#include <soc/samsung/exynos/debug-snapshot.h>

/* the firmware's structures, as this kernel sees them, against the firmware's own layout */
#include <soc/samsung/esca/esca_drv.h>
#include "layout_check.h"

static atomic_long_t esca_log_entries;

void dbg_snapshot_expire_watchdog_with_msg(const char *msg)
{
	panic("%s", msg);
}

void dbg_snapshot_esca(unsigned long long time, const char *str, unsigned int value)
{
	atomic_long_inc(&esca_log_entries);
}

static void (*esca_stop_firmware)(void);

static int esca_reboot_notify(struct notifier_block *nb, unsigned long action, void *data)
{
	if (esca_stop_firmware)
		esca_stop_firmware();
	return NOTIFY_DONE;
}

static struct notifier_block esca_reboot_nb = {
	.notifier_call = esca_reboot_notify,
};

void exynos_reboot_register_esca_ops(void (*stop_firmware)(void))
{
	if (esca_stop_firmware)
		return;
	esca_stop_firmware = stop_firmware;
	register_reboot_notifier(&esca_reboot_nb);
}
