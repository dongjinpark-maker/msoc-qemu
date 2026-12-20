/*
 * Copyright (c) 2015 Samsung Electronics Co., Ltd.
 *		http://www.samsung.com
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */

#include <soc/samsung/esca/esca_drv.h>

void __iomem *fvmap_base_address;

void *get_fvmap_base(void)
{
	return fvmap_base_address;
}
EXPORT_SYMBOL_GPL(get_fvmap_base);

u32 get_esca_secure_size(u32 esca_layer)
{
	struct framework_dbg *framework_dbg = NULL;
	u64 sram_base = 0, framework_dbg_addr = 0;

	get_plugin_dbg_addr(esca_layer, 0, &sram_base, &framework_dbg_addr);

	if (framework_dbg_addr) {
		framework_dbg = (struct framework_dbg *)(framework_dbg_addr);
		return framework_dbg->sec_size;
	}

	return 0;
}
EXPORT_SYMBOL_GPL(get_esca_secure_size);

u32 get_esca_nonsecure_size(u32 esca_layer)
{
	struct framework_dbg *framework_dbg = NULL;
	u64 sram_base = 0, framework_dbg_addr = 0;

	get_plugin_dbg_addr(esca_layer, 0, &sram_base, &framework_dbg_addr);

	if (framework_dbg_addr) {
		framework_dbg = (struct framework_dbg *)(framework_dbg_addr);
		return framework_dbg->nsec_size;
	}

	return 0;
}
EXPORT_SYMBOL_GPL(get_esca_nonsecure_size);

/*
 * msoc: esca_init_eint_clk_req(), esca_init_eint_nfc_clk_req(), esca_init_eint_uwb_clk_req()
 * and esca_enable_flexpmu_profiler() of the vendor source are left out. They hand a request
 * to the FLEXPMU plugin through PMU_SPARE7 and wait for the firmware to clear a bit; the
 * firmware of this machine has no such plugin.
 */

void get_plugin_dbg_addr(u32 esca_layer, u32 pid, u64 *sram_base, u64 *dbg_addr)
{
	struct esca_framework *framework;
	struct plugin *plugins;
	struct esca_info *esca;

	esca = exynos_esca[esca_layer];

	framework = esca->initdata;
	plugins = (struct plugin *)(esca->sram_base + framework->plugins);

	if (plugins[pid].dbg) {
		*sram_base = (u64)(esca->sram_base);
		*dbg_addr = (u64)(esca->sram_base + plugins[pid].dbg);
	}
	else {
		pr_err("[ESCA] plugin_dbg offset error!\n");
	}
}
EXPORT_SYMBOL_GPL(get_plugin_dbg_addr);
