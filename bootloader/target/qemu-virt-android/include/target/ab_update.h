/*
 * A/B slot selection. Function names follow the Exynos850 LK (platform ab_update.c).
 *
 * The slot metadata itself is not the Exynos "slotinfo" record: Cuttlefish's boot control
 * HAL uses the AOSP default layout (struct bootloader_control, magic "BCAB") in the misc
 * partition at offset 2048, so the bootloader has to read and write that one.
 */
#pragma once

#include <lk/compiler.h>

#define AB_SLOT_A               0
#define AB_SLOT_B               1
#define AB_ERROR_NOT_SUPPORT    (-1)
#define AB_ERROR_NO_SLOT        (-2)

__BEGIN_CDECLS

int ab_update_support(void);

/* The slot chosen for this boot. Slot A until ab_update_slot_info_bootloader() has run. */
int ab_current_slot(void);

/*
 * Run once per boot: choose the slot, use up one boot attempt if the slot has not been
 * marked successful yet, and write the metadata back. Returns the slot or an AB_ERROR_*.
 */
int ab_update_slot_info_bootloader(void);

/* fastboot set_active: give the slot top priority and fresh attempts. */
int ab_set_active(int slot);

/* fastboot getvar slot-successful / slot-unbootable / slot-retry-count */
int ab_slot_successful(int slot);
int ab_slot_unbootable(int slot);
int ab_slot_retry_count(int slot);

__END_CDECLS
