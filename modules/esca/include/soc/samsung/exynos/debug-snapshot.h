/* SPDX-License-Identifier: GPL-2.0 */
/*
 * msoc: stand-in for the vendor kernel's debug snapshot (DSS) header, with only what the
 * ESCA driver uses. The functions are in msoc_compat.c.
 */
#ifndef MSOC_ESCA_DEBUG_SNAPSHOT_H
#define MSOC_ESCA_DEBUG_SNAPSHOT_H

#include <linux/types.h>

/* The vendor kernel lets the watchdog reset the system here; this one panics. */
void dbg_snapshot_expire_watchdog_with_msg(const char *msg);
/* One entry of the firmware's log, for the vendor's snapshot memory: counted, not kept. */
void dbg_snapshot_esca(unsigned long long time, const char *str, unsigned int value);
/* Registers a memory item for the bootloader's dump: nothing to register with here. */
static inline int dbg_snapshot_add_bl_item_info(const char *name, u64 paddr, u64 size)
{
	return 0;
}

#endif
