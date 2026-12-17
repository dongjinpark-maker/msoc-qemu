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
 * Ported from the Exynos850 LK (app/exynos_main/boot/cmd_boot.c) to upstream LK.
 *
 * The order of work is the Exynos one: load the boot images, verify them, prepare the
 * device tree and command line, hand over to the kernel. What the Exynos source does
 * through SFRs, PMIC, RPMB or SMC calls goes through target/board.h here.
 *
 * Changes from the Exynos source:
 *  - only the used part of each partition is read, after its header is checked;
 *  - the device tree comes from the board (QEMU generates it); vendor_boot's dtb and the
 *    dtbo partition are not used, and the SoC specific nodes (/ect, secure DRAM, modem,
 *    display) are not edited;
 *  - bootargs are kept as one string instead of the fixed 64 entry table;
 *  - verification runs AOSP's current libavb (see avb_main.c, avb_ops.c);
 *  - recovery and fastbootd are requested through the misc partition, which Android has
 *    already written, so nothing is written there on the way to fastbootd;
 *  - the kernel is entered through board_jump_to_kernel() (see target kernel_jump.c).
 */

#include <boot.h>

#include <arch/ops.h>
#include <libfdt.h>
#include <lk/debug.h>
#include <lk/err.h>
#include <part.h>
#include <platform.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <target/ab_update.h>
#include <target/board.h>
#include <target/boot_layout.h>
#include <target/bootinfo.h>

#include "tee_session.h"

void *fdt_dtb;

static char cmdline[AVB_CMD_MAX_SIZE];
static char verifiedbootstate[AVB_VBS_MAX_SIZE];

static char bootargs[BUFFER_SIZE];

/* arm64 Linux Image header (Documentation/arch/arm64/booting.rst) */
struct arm64_image_header {
    uint32_t code0;
    uint32_t code1;
    uint64_t text_offset;
    uint64_t image_size;
    uint64_t flags;
    uint64_t res2;
    uint64_t res3;
    uint64_t res4;
    uint32_t magic;
    uint32_t res5;
};
#define ARM64_IMAGE_MAGIC   0x644d5241  /* "ARM\x64" */

static uint64_t kernel_entry_addr;
static uint64_t kernel_image_size;

const char *get_fdt_bootargs(void) {
    int noff = fdt_path_offset(fdt_dtb, "/chosen");

    return (noff >= 0) ? fdt_getprop(fdt_dtb, noff, "bootargs", NULL) : NULL;
}

int set_fdt_bootargs(const char *str) {
    int noff = fdt_path_offset(fdt_dtb, "/chosen");

    if (noff < 0) {
        noff = fdt_add_subnode(fdt_dtb, 0, "chosen");
    }
    if (noff < 0) {
        printf("fdt: no /chosen: %s\n", fdt_strerror(noff));
        return noff;
    }

    int ret = fdt_setprop_string(fdt_dtb, noff, "bootargs", str);
    if (ret) {
        printf("fdt: cannot set bootargs: %s\n", fdt_strerror(ret));
    }
    return ret;
}

static int add_val(const char *key, const char *val) {
    size_t len = strlen(bootargs);

    if (key == NULL) {
        printf("Wrong input property is NULL\n");
        return -1;
    }

    if (val == NULL) {
        snprintf(bootargs + len, sizeof(bootargs) - len, "%s%s", len ? " " : "", key);
    } else {
        snprintf(bootargs + len, sizeof(bootargs) - len, "%s%s=%s", len ? " " : "", key, val);
    }
    return 0;
}

static int bootargs_process(void) {
    char buf[16];
    int ret = 0;

    add_val("androidboot.bootloader", board_bootloader_version());

    /* reason */
    memset(buf, 0, sizeof(buf));
    board_boot_reason(buf, sizeof(buf));
    if (add_val("androidboot.bootreason", buf)) {
        printf("Add bootreason failed\n");
        return -1;
    }

    /*
     * Recovery and fastbootd run from the recovery resources of the ramdisk; init only
     * leaves the ramdisk for the real system when it is told this is a normal boot.
     */
    if (!is_recovery_reboot_mode() && !is_fastbootd_reboot_mode()) {
        add_val("androidboot.force_normal_boot", "1");
    } else {
        printf("Enter recovery mode...\n");
    }

    /* slot_suffix: AB booting slot */
    ret = ab_current_slot();
    if (ret != AB_ERROR_NOT_SUPPORT) {
        memset(buf, 0, sizeof(buf));
        snprintf(buf, sizeof(buf), "%s", (ret == AB_SLOT_B) ? "_b" : "_a");
        if (add_val("androidboot.slot_suffix", buf)) {
            printf("slot_suffix set failed\n");
            return -1;
        }
        printf("AB Slot suffix set %s\n", buf);
    }

    return 0;
}

static void set_bootargs(void) {
    const char *np = get_fdt_bootargs();

    strlcpy(bootargs, np ? np : "", sizeof(bootargs));

    /* add bootargs for bootmode reason, etc */
    bootargs_process();

    set_fdt_bootargs(bootargs);
    printf("\nupdated bootargs: %s\n", bootargs);
}

/*
 * Start from the board's device tree, with room to add properties. Words the first stage
 * was given for LK itself ("lk.*") are not passed on to the kernel.
 */
static int prepare_base_dtb(void) {
    const void *base = board_base_dtb();
    int ret;

    if (!base || fdt_check_header(base)) {
        printf("No device tree from the board\n");
        return -1;
    }
    if (fdt_totalsize(base) + 0x10000 > DT_MAX_SIZE) {
        printf("Device tree too large (%u bytes)\n", fdt_totalsize(base));
        return -1;
    }

    ret = fdt_open_into(base, fdt_dtb, fdt_totalsize(base) + 0x10000);
    if (ret) {
        printf("libfdt fdt_open_into(): %s\n", fdt_strerror(ret));
        return ret;
    }

    const char *np = get_fdt_bootargs();
    char *kept = bootargs;

    kept[0] = '\0';
    while (np && *np) {
        while (*np == ' ') {
            np++;
        }

        const char *end = strchr(np, ' ');
        const size_t len = end ? (size_t)(end - np) : strlen(np);

        if (len && strncmp(np, "lk.", 3) != 0) {
            kept += snprintf(kept, sizeof(bootargs) - (kept - bootargs), "%s%.*s",
                             kept == bootargs ? "" : " ", (int)len, np);
        }
        np += len;
    }
    return set_fdt_bootargs(bootargs);
}

static int configure_dtb(void) {
    struct boot_img_hdr_v4 *b_hdr = boot_phys_to_virt(BOOT_BASE);
    struct vendor_boot_img_hdr_v4 *vb_hdr = boot_phys_to_virt(VENDOR_BOOT_BASE);
    static char str[BUFFER_SIZE];
    static char buffer[BUFFER_SIZE];
    const char *np;
    int noff;
    int ret;

    ret = prepare_base_dtb();
    if (ret) {
        return ret;
    }

    /* command lines of the boot images, then the board's own words */
    get_bootargs_from_boot(buffer, sizeof(buffer), b_hdr, vb_hdr);

    np = get_fdt_bootargs();
    if (!np || !np[0]) {
        snprintf(str, BUFFER_SIZE, "%s", buffer);
    } else {
        snprintf(str, BUFFER_SIZE, "%s %s", np, buffer);
    }

    board_extra_cmdline(buffer, sizeof(buffer));
    if (buffer[0]) {
        strlcat(str, " ", sizeof(str));
        strlcat(str, buffer, sizeof(str));
    }
    set_fdt_bootargs(str);

    printf("\nbootargs: %s\n", get_fdt_bootargs());

    set_bootargs();

    /* set AVB args */
    np = get_fdt_bootargs();
    snprintf(str, BUFFER_SIZE, "%s %s %s", np, cmdline, verifiedbootstate);
    set_fdt_bootargs(str);
    printf("\nupdated avb bootargs: %s\n", get_fdt_bootargs());

    if (b_hdr->header_version == 4) {
        load_bootconfig_v4();
    }

    ret = board_fixup_fdt(fdt_dtb);
    if (ret) {
        printf("fdt: board nodes: %s\n", fdt_strerror(ret));
        return ret;
    }

    ret = pvmfw_fixup_fdt(fdt_dtb);
    if (ret) {
        printf("fdt: pvmfw region: %s\n", fdt_strerror(ret));
        return ret;
    }

    noff = fdt_path_offset(fdt_dtb, "/chosen");
    ret = fdt_setprop_u64(fdt_dtb, noff, "linux,initrd-start", RAMDISK_BASE);
    if (!ret) {
        ret = fdt_setprop_u64(fdt_dtb, noff, "linux,initrd-end",
                              RAMDISK_BASE + get_ramdisk_size_v4());
    }
    if (ret) {
        printf("fdt: cannot set initrd: %s\n", fdt_strerror(ret));
        return ret;
    }
    printf("initrd-start: 0x%lx\n", RAMDISK_BASE);
    printf("initrd-end: 0x%lx\n", RAMDISK_BASE + get_ramdisk_size_v4());

    fdt_pack(fdt_dtb);
    return 0;
}

/* Bytes of a boot or init_boot partition that the image occupies; 0 when it is not one. */
static uint64_t boot_image_size(const void *hdr) {
    const struct boot_img_hdr_v4 *b = hdr;
    uint64_t size;

    if (memcmp(b->magic, BOOT_MAGIC, BOOT_MAGIC_SIZE) != 0 ||
        (b->header_version != 3 && b->header_version != 4)) {
        return 0;
    }

    size = BOOT_IMAGE_HEADER_V4_PAGESIZE;
    size += ALIGN((uint64_t)b->kernel_size, BOOT_IMAGE_HEADER_V4_PAGESIZE);
    size += ALIGN((uint64_t)b->ramdisk_size, BOOT_IMAGE_HEADER_V4_PAGESIZE);
    if (b->header_version == 4) {
        size += ALIGN((uint64_t)b->signature_size, BOOT_IMAGE_HEADER_V4_PAGESIZE);
    }
    return size;
}

static uint64_t vendor_boot_image_size(const void *hdr) {
    const struct vendor_boot_img_hdr_v4 *vb = hdr;
    uint64_t size;

    if (memcmp(vb->magic, VENDOR_BOOT_MAGIC, VENDOR_BOOT_MAGIC_SIZE) != 0 ||
        (vb->header_version != 3 && vb->header_version != 4) ||
        vb->page_size < 512 || (vb->page_size & (vb->page_size - 1))) {
        return 0;
    }

    size = ALIGN((uint64_t)vb->header_size, vb->page_size);
    size += ALIGN((uint64_t)vb->vendor_ramdisk_size, vb->page_size);
    size += ALIGN((uint64_t)vb->dtb_size, vb->page_size);
    if (vb->header_version == 4) {
        size += ALIGN((uint64_t)vb->vendor_ramdisk_table_size, vb->page_size);
        size += ALIGN((uint64_t)vb->bootconfig_size, vb->page_size);
    }
    return size;
}

/* Read the image of an A/B partition to a fixed address. Returns 1 when there is no such partition. */
static int load_part_image(const char *name, unsigned long base, unsigned long max,
                           uint64_t (*image_size)(const void *)) {
    void *part = part_get_ab(name);
    uint8_t *buf = boot_phys_to_virt(base);
    uint64_t size;

    if (part == 0) {
        return 1;
    }

    if (part_read_partial(part, buf, 0, BOOT_IMAGE_HEADER_V4_PAGESIZE)) {
        printf("Partition '%s': read error\n", part_get_name(part));
        return -1;
    }

    size = image_size(buf);
    if (size == 0 || size > max || size > part_get_size_in_bytes(part)) {
        printf("Partition '%s': not a valid image (size 0x%llx)\n", part_get_name(part),
               (unsigned long long)size);
        return -1;
    }

    if (part_read_partial(part, buf + BOOT_IMAGE_HEADER_V4_PAGESIZE,
                          BOOT_IMAGE_HEADER_V4_PAGESIZE, size - BOOT_IMAGE_HEADER_V4_PAGESIZE)) {
        printf("Partition '%s': read error\n", part_get_name(part));
        return -1;
    }

    printf("%s loaded from '%s' partition (0x%llx bytes)\n", name, part_get_name(part),
           (unsigned long long)size);
    avb_preload_add(part_get_name(part), base, size, max);
    return 0;
}

/*
 * load images from the boot / init_boot / vendor_boot partitions of the current slot.
 *
 * A/B devices have no recovery partition: recovery and fastbootd boot the same images and
 * differ only in what the bootloader tells init.
 */
int load_boot_images(void) {
    console_cmd_args argv[8];
    struct boot_img_hdr_v4 *b_hdr = boot_phys_to_virt(BOOT_BASE);
    const struct arm64_image_header *k_hdr;
    unsigned int ab_support = 0;
    unsigned int boot_val = 0;
    int err;

    ab_support = ab_update_support();
    boot_val = get_reboot_mode();
    printf("%s: AB[%d], boot_val[0x%02X]\n", __func__, ab_support, boot_val);

    memset(argv, 0, sizeof(argv));
    argv[1].u = BOOT_BASE;
    argv[3].u = RAMDISK_BASE;
    argv[4].u = DT_BASE;
    argv[5].u = 0x0;

    avb_preload_reset();

    /* ensure ramdisk image loaded in 0 initialized area */
    memset(boot_phys_to_virt(RAMDISK_BASE), 0, 0x200000);

    err = load_part_image("boot", BOOT_BASE, BOOT_MAX_SIZE, boot_image_size);
    if (err) {
        if (err > 0) {
            printf("Partition 'boot' does not exist\n");
        }
        return -1;
    }

    switch (b_hdr->header_version) {
        case 4:
            argv[7].u = INIT_BOOT_BASE;
            err = load_part_image("init_boot", INIT_BOOT_BASE, INIT_BOOT_MAX_SIZE,
                                  boot_image_size);
            if (err > 0) {
                printf("Partition 'init_boot' does not exist, skip init_boot loading\n");
                argv[7].u = 0;
            } else if (err) {
                return -1;
            }
        /* Fall through */
        case 3:
            argv[6].u = VENDOR_BOOT_BASE;
            err = load_part_image("vendor_boot", VENDOR_BOOT_BASE, VENDOR_BOOT_MAX_SIZE,
                                  vendor_boot_image_size);
            if (err) {
                if (err > 0) {
                    printf("Partition 'vendor_boot' does not exist\n");
                }
                return -1;
            }
            break;
        default:
            printf("Boot image header version %u is not supported\n", b_hdr->header_version);
            return -1;
    }

    /* pvmfw for pKVM (pvmfw.c); without it the device runs no protected VM */
    if (board_kernel_at_el2()) {
        err = load_part_image("pvmfw", PVMFW_IMAGE_BASE, PVMFW_IMAGE_MAX_SIZE, boot_image_size);
        if (err == 0) {
            pvmfw_image_loaded();
        } else {
            printf("pvmfw: %s, protected VMs will not start\n",
                   err > 0 ? "no pvmfw partition" : "image not loaded");
        }
    }

    /* The kernel says where in a 2 MiB aligned block it wants to sit and how much it needs. */
    k_hdr = (const void *)((const uint8_t *)b_hdr + ALIGN(b_hdr->header_size,
                                                           BOOT_IMAGE_HEADER_V4_PAGESIZE));
    if (b_hdr->kernel_size < sizeof(*k_hdr) || k_hdr->magic != ARM64_IMAGE_MAGIC) {
        printf("Kernel is not an uncompressed arm64 Image\n");
        return -1;
    }
    kernel_image_size = MAX(k_hdr->image_size, (uint64_t)b_hdr->kernel_size);
    if (k_hdr->text_offset + kernel_image_size > LINUX_KERNEL_MAX_SIZE) {
        printf("Kernel needs 0x%llx bytes, more than the 0x%lx reserved\n",
               (unsigned long long)kernel_image_size, LINUX_KERNEL_MAX_SIZE);
        return -1;
    }
    kernel_entry_addr = LINUX_KERNEL_BASE + k_hdr->text_offset;
    argv[2].u = kernel_entry_addr;

    err = cmd_scatter_load_boot(8, argv);
    if (err) {
        return err;
    }

    return 0;
}

int cmd_boot(int argc, const console_cmd_args *argv) {
    unsigned int val;
    uint32_t recovery_mode = 0;
    uint32_t avb_ret = 0;
    uint32_t lock_state;
    int ab_ret = 0;
    int err;
    const lk_time_t start = current_time();

    err = boot_mem_init();
    if (err) {
        return err;
    }

    fdt_dtb = boot_phys_to_virt(DT_BASE);

    err = load_boot_images();
    if (err) {
        return err;
    }

    val = get_reboot_mode();
    if ((val == REBOOT_MODE_RECOVERY) || (val == REBOOT_MODE_FASTBOOT_USER)) {
        recovery_mode = 1;
    }

    cmdline[0] = '\0';
    strlcpy(verifiedbootstate, "androidboot.verifiedbootstate=", sizeof(verifiedbootstate));

    ab_ret = ab_current_slot();
    if (ab_ret == AB_ERROR_NOT_SUPPORT) {
        avb_ret = avb_main("", cmdline, verifiedbootstate, recovery_mode);
    } else if (ab_ret == AB_SLOT_B) {
        avb_ret = avb_main("_b", cmdline, verifiedbootstate, recovery_mode);
    } else {
        avb_ret = avb_main("_a", cmdline, verifiedbootstate, recovery_mode);
    }

    lock_state = get_lock_state();
    printf("lock state: %d\n", lock_state);
    if (lock_state) {
        if (avb_ret) {
            printf("AVB failed! Resetting!\n");
            board_reset();
        }
    }

#if MSOC_TRUSTY_FFA
    /*
     * What the TEE gives the bootloader (tee_session.c): the DICE artifacts pvmfw's
     * certificate is made from, and Secretkeeper's key.
     */
    {
        static struct tee_boot_info tee;
        /* boot image header: os_version = (A << 25 | B << 18 | C << 11) | ((Y - 2000) << 4 | M) */
        const uint32_t osv = ((struct boot_img_hdr_v4 *)boot_phys_to_virt(BOOT_BASE))->os_version;
        const struct tee_keymint_boot km = {
            .rot = avb_boot_rot(),
            .os_version = ((osv >> 25) & 0x7f) * 10000 + ((osv >> 18) & 0x7f) * 100 +
                          ((osv >> 11) & 0x7f),
            .os_patchlevel = (2000 + ((osv >> 4) & 0x7f)) * 100 + (osv & 0xf),
        };
        const int tee_ret = tee_boot_session(&tee, true, &km);

        pvmfw_set_dice_handover(tee.dice_handover, tee_ret ? 0 : tee.dice_handover_size);
        pvmfw_set_secretkeeper_key(tee.secretkeeper_key, tee.secretkeeper_key_size);
    }
#endif

    if (pvmfw_is_loaded()) {
        pvmfw_set_root_of_trust(cmdline, verifiedbootstate);
        pvmfw_prepare(lock_state != 0);
    }

    err = configure_dtb();
    if (err) {
        return err;
    }

    /* The kernel reads these with its own, uncached, view of memory at first. */
    arch_sync_cache_range((addr_t)boot_phys_to_virt(kernel_entry_addr), kernel_image_size);
    arch_clean_cache_range((addr_t)boot_phys_to_virt(RAMDISK_BASE), get_ramdisk_size_v4());
    arch_clean_cache_range((addr_t)fdt_dtb, fdt_totalsize(fdt_dtb));

    printf("\nStarting kernel at 0x%llx in EL%d, dtb at 0x%lx (%u ms in the bootloader app)\n\n",
           (unsigned long long)kernel_entry_addr, board_kernel_at_el2() ? 2 : 1, DT_BASE,
           (unsigned)(current_time() - start));

    /*
     * Exynos notifies EL3_MON here (SMC_CMD_END_OF_BOOTLOADER); there is no EL3 firmware
     * below this bootloader yet.
     */
    board_jump_to_kernel(kernel_entry_addr, DT_BASE);

    return 0;
}

STATIC_COMMAND_START
STATIC_COMMAND("boot", "start kernel booting", &cmd_boot)
STATIC_COMMAND_END(boot);
