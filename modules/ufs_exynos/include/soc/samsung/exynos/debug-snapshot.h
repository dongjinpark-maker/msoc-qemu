/* SPDX-License-Identifier: GPL-2.0 */
/* msoc: stand-in for the vendor's debug snapshot. The vendor kernel lets the watchdog reset
 * the system here; this one panics. */
#ifndef MSOC_UFS_DEBUG_SNAPSHOT_H
#define MSOC_UFS_DEBUG_SNAPSHOT_H

#include <linux/panic.h>

static inline void dbg_snapshot_expire_watchdog_with_msg(const char *msg)
{
	panic("%s", msg);
}

#endif
