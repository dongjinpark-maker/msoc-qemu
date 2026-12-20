/* SPDX-License-Identifier: GPL-2.0 */
/*
 * msoc: stand-in for the vendor kernel's reboot driver header. The ESCA driver registers the
 * function that stops the firmware before a reboot; msoc_compat.c calls it from a reboot
 * notifier.
 */
#ifndef MSOC_ESCA_EXYNOS_RESET_H
#define MSOC_ESCA_EXYNOS_RESET_H

void exynos_reboot_register_esca_ops(void (*stop_firmware)(void));

#endif
