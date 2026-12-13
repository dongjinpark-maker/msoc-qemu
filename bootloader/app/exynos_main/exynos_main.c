/*
 * Copyright@ Samsung Electronics Co. LTD
 *
 * This software is proprietary of Samsung Electronics.
 * No part of this software, either material or conceptual may be copied or distributed, transmitted,
 * transcribed, stored in a retrieval system or translated into any human or computer language in any form by any means,
 * electronic, mechanical, manual or otherwise, or disclosed
 * to third parties without the express written permission of Samsung Electronics.
 */

/*
 * Ported from the Exynos850 LK (app/exynos_main/exynos_main.c) to upstream LK.
 *
 * Decides at power-on whether to boot Android or stay in fastboot, in the order the Exynos
 * bootloader checks things. Checks that need Exynos hardware (key GPIO, PMIC reset cause,
 * RST_STAT, ramdump scratch) call target/board.h or are noted where they were.
 */

#include <app.h>
#include <boot.h>
#include <lib/fastboot.h>
#include <lk/debug.h>
#include <part.h>
#include <stdio.h>
#include <stdlib.h>
#include <target/ab_update.h>
#include <target/board.h>
#include <target/boot_layout.h>
#include <target/bootinfo.h>

/*
 * Exynos: start_usb_gadget() brings up the USB device controller and serves fastboot from
 * its interrupt handler, so the boot task simply ends. This machine has no USB device
 * controller; fastboot runs over TCP in this thread (lib/fastboot) and comes back here when
 * the host sends "continue". Returns non-zero when fastboot could not be served.
 */
static int start_fastboot(void) {
    return fastboot_start();
}

static void exynos_boot_task(const struct app_descriptor *app, void *args) {
    int chk_wtsr_smpl;
    int err;

    board_secure_os_probe();

    if (boot_mem_init() || part_init() <= 0) {
        printf("No memory layout or no disk: staying in the bootloader\n");
        start_fastboot();
        return;
    }

    /*
     * Exynos: a boot started by the debugger (no magic in DRAM from the earlier stages)
     * skips auto booting. There is no earlier stage here yet.
     */

    if (exynos_key_check() == KEY_DETECT) {
        start_fastboot();
        return;
    }

    if (is_first_boot()) {
        ab_update_slot_info_bootloader();
    }

    /* check SMPL & WTSR */
    chk_wtsr_smpl = chk_smpl_wtsr();
    if (chk_wtsr_smpl) {
        printf("Abnormal PMIC reset cause detected: %d\n", chk_wtsr_smpl);
        goto fastboot;
    }

    /* Fastboot upload or download check */
    if (!is_first_boot()) {
        printf("Entering fastboot: not first_boot\n");
        goto download;
    } else if (get_reboot_mode() == REBOOT_MODE_FASTBOOT) {
        printf("Entering fastboot: reboot bootloader command\n");
        set_reboot_mode(0);
        goto download;
    } else {
        goto reboot;
    }

download:
    if (start_fastboot()) {
        /* no way to serve fastboot (no network): booting is the only useful thing left */
        printf("fastboot unavailable: continuing with a normal boot\n");
    }
    /* "fastboot continue", or flashing may have changed the slot or the images */
    ab_update_slot_info_bootloader();

reboot:
    err = cmd_boot(0, 0);
    if (err) {
        goto fastboot;
    }

    return;

fastboot:
    start_fastboot();
    return;
}

APP_START(exynos_boot)
    .entry = exynos_boot_task,
    /* LK's default thread stack is one page; libavb and the string work here need more */
    .flags = APP_FLAG_CUSTOM_STACK_SIZE,
    .stack_size = 64 * 1024,
APP_END
