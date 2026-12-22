/* SPDX-License-Identifier: GPL-2.0 */
/* msoc: stand-in for the vendor's memory logger: what is written goes to the kernel log. */
#ifndef MSOC_UFS_MEMLOGGER_H
#define MSOC_UFS_MEMLOGGER_H

#include <linux/err.h>
#include <linux/printk.h>
#include <linux/types.h>

#define MEMLOG_LEVEL_EMERG	0

struct device;
struct memlog_obj { int unused; };
struct memlog_ops {
	int (*log_status_notify)(struct memlog_obj *obj, u32 flags);
	int (*log_level_notify)(struct memlog_obj *obj, u32 flags);
	int (*log_enable_notify)(struct memlog_obj *obj, u32 flags);
	int (*file_ops_completed)(struct memlog_obj *obj, u32 flags);
};
struct memlog {
	struct memlog_ops ops;
	struct memlog_obj obj;
};

static inline int memlog_register(const char *name, struct device *dev, struct memlog **desc)
{
	static struct memlog log;

	*desc = &log;
	return 0;
}
static inline struct memlog_obj *memlog_alloc_printf(struct memlog *desc, size_t size,
		struct memlog_obj *file_obj, const char *name, u32 uflag)
{
	return &desc->obj;
}
#define memlog_write_printf(obj, level, fmt, ...) pr_err(fmt, ##__VA_ARGS__)

#endif
