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
 * Ported from the Exynos850 LK (app/exynos_main/boot/cmd_scatter_load_boot.c) to upstream LK.
 *
 * Splits the boot images that load_boot_images() read into memory: kernel, the ramdisks in
 * the order the kernel expects, and the bootconfig trailer behind the last ramdisk.
 *
 * Changes from the Exynos source:
 *  - addresses are physical and translated, because upstream LK runs with its own MMU setup;
 *  - image magics and sizes are checked before anything is copied;
 *  - header versions 1 and 2 are not carried over (GKI needs 3 or later);
 *  - the vendor_boot bootconfig section and the board's bootconfig go into the trailer as
 *    they are, instead of passing through the kernel command line; the buffer is 32 KiB
 *    instead of 4 KiB.
 */

#include <boot.h>

#include <libfdt.h>
#include <lk/debug.h>
#include <lk/err.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <target/board.h>
#include <target/boot_layout.h>

#define TAG                 "BHDR_V4"

static uint64_t ramdisk_addr;
static uint64_t ramdisk_base;

#define BOOT_ALIGN(X)       ALIGN(X, BOOT_IMAGE_HEADER_V4_PAGESIZE)
#define VND_BOOT_ALIGN(X)   ALIGN(X, vb_hdr->page_size)

#define COPY_BOOT(_name, _offset, _dest, _size) \
    copy_binary(_name, boot_addr, _offset, _dest, _size)

#define COPY_VNDBOOT(_name, _offset, _dest, _size) \
    copy_binary(_name, vendor_boot_addr, _offset, _dest, _size)

#define COPY_INIT_BOOT(_name, _offset, _dest, _size) \
    copy_binary(_name, init_boot_addr, _offset, _dest, _size)

static void copy_binary(const char *name, uint64_t src, uint64_t offset, uint64_t dest,
                        uint32_t size) {
    printf("Load %-16s From: 0x%-10llX To: 0x%-10llX size: 0x%X\n", name,
           (unsigned long long)(src + offset), (unsigned long long)dest, size);
    memcpy(boot_phys_to_virt(dest), boot_phys_to_virt(src + offset), (size_t)size);
}

static const char android_bootargs_keyword[] = "androidboot.";
static const char android_bootconfig_magic[] = "#BOOTCONFIG\n";
static const char android_bootconfig_args[] = "bootconfig";
static char kernel_cmdline[BUFFER_SIZE];
static char bootconfig[BOOTCONFIG_MAX_SIZE];
static int cmd_ptr;
static int bootconfig_ptr;

/* One "key=value" line of bootconfig. */
static void bootconfig_add(const char *text, size_t len) {
    if (bootconfig_ptr + len + 2 > sizeof(bootconfig)) {
        printf("[%s] bootconfig full, dropped: %.*s\n", TAG, (int)len, text);
        return;
    }
    memcpy(bootconfig + bootconfig_ptr, text, len);
    bootconfig_ptr += len;
    if (len && text[len - 1] != '\n') {
        bootconfig[bootconfig_ptr++] = '\n';
    }
}

void get_bootargs_from_boot(char *bootargs, size_t len, struct boot_img_hdr_v4 *b_hdr,
                            struct vendor_boot_img_hdr_v4 *vb_hdr) {
    size_t idx = 0;

    bootargs[0] = '\0';

    if (b_hdr->cmdline[0] && !b_hdr->cmdline[BOOT_ARGS_SIZE + BOOT_EXTRA_ARGS_SIZE - 1]) {
        idx += snprintf(bootargs + idx, len - idx, "%s", b_hdr->cmdline);
    }

    if (vb_hdr->cmdline[0] && !vb_hdr->cmdline[VENDOR_BOOT_ARGS_SIZE - 1] && idx < len) {
        idx += snprintf(bootargs + idx, len - idx, "%s%s", idx ? " " : "", vb_hdr->cmdline);
    }

    if (vb_hdr->header_version >= 4 && vb_hdr->bootconfig_size) {
        const char *section = (const char *)vb_hdr
                              + VND_BOOT_ALIGN(vb_hdr->header_size)
                              + VND_BOOT_ALIGN(vb_hdr->vendor_ramdisk_size)
                              + VND_BOOT_ALIGN(vb_hdr->dtb_size)
                              + VND_BOOT_ALIGN(vb_hdr->vendor_ramdisk_table_size);

        bootconfig_add(section, strnlen(section, vb_hdr->bootconfig_size));
    }

    printf("bootargs from boot = %s\n", bootargs);
}

static int get_checksum(void *start, int size) {
    unsigned char *ptr = start;
    int checksum_ret = 0;

    while (size--) {
        checksum_ret += *ptr++;
    }

    return checksum_ret;
}

static void add_cmdline(const char *word, size_t len) {
    if (cmd_ptr + len + 2 > sizeof(kernel_cmdline)) {
        return;
    }
    if (cmd_ptr) {
        kernel_cmdline[cmd_ptr++] = ' ';
    }
    memcpy(kernel_cmdline + cmd_ptr, word, len);
    cmd_ptr += len;
    kernel_cmdline[cmd_ptr] = '\0';
}

static bool is_bootconfig(const char *word, size_t len) {
    const size_t key = sizeof(android_bootargs_keyword) - 1;

    return len > key && strncmp(word, android_bootargs_keyword, key) == 0;
}

static bool is_bootconfig_enabled(const char *bootargs) {
    const size_t key = sizeof(android_bootconfig_args) - 1;
    const char *p = bootargs;

    /* the word "bootconfig" on its own, not a parameter that merely contains it */
    while ((p = strstr(p, android_bootconfig_args)) != NULL) {
        const bool starts = (p == bootargs) || (p[-1] == ' ');
        const bool ends = (p[key] == '\0') || (p[key] == ' ');

        if (starts && ends) {
            printf("[%s] Bootconfig is Enabled!\n", TAG);
            return true;
        }
        p += key;
    }

    printf("[%s] Bootconfig is Disabled!\n", TAG);
    return false;
}

/*
 * To Prevent VTS issue by checking proc/cmdline and proc/bootconfig,
 * Bootloader remove all bootconfig from cmdline when bootconfig is enabled
 */
static void extract_bootconfig(void) {
    const char *np = get_fdt_bootargs();

    if (!np || !is_bootconfig_enabled(np)) {
        return;
    }

    cmd_ptr = 0;
    kernel_cmdline[0] = '\0';

    while (*np) {
        while (*np == ' ') {
            np++;
        }

        const char *end = strchr(np, ' ');
        const size_t len = end ? (size_t)(end - np) : strlen(np);

        if (len == 0) {
            break;
        }
        if (is_bootconfig(np, len)) {
            bootconfig_add(np, len);
        } else {
            add_cmdline(np, len);
        }
        np += len;
    }

    printf("Kernel Cmdline: %s\n", kernel_cmdline);

    set_fdt_bootargs(kernel_cmdline);
}

static void append_bootconfig_to_ramdisk(void) {
    uint64_t bootconfig_base;
    uint32_t bootconfig_size;
    uint8_t *p;

    if (ramdisk_addr + bootconfig_ptr + 32 > ramdisk_base + RAMDISK_MAX_SIZE) {
        panic("[%s] no room for bootconfig behind the ramdisk\n", TAG);
    }

    bootconfig_base = ramdisk_addr;

    /* Bootconfig Parameters */
    memcpy(boot_phys_to_virt(ramdisk_addr), bootconfig, bootconfig_ptr);
    ramdisk_addr += bootconfig_ptr;

    /* The size field must sit on a 4 byte boundary; the padding counts as parameters. */
    while (ramdisk_addr & 3) {
        *(uint8_t *)boot_phys_to_virt(ramdisk_addr++) = '\0';
    }
    bootconfig_size = ramdisk_addr - bootconfig_base;

    /* Bootconfig Parameters Size, then checksum (both little endian) */
    p = boot_phys_to_virt(ramdisk_addr);
    const uint32_t trailer[2] = {
        bootconfig_size,
        (uint32_t)get_checksum(boot_phys_to_virt(bootconfig_base), bootconfig_size),
    };
    memcpy(p, trailer, sizeof(trailer));
    ramdisk_addr += sizeof(trailer);

    /* Bootconfig Magic String */
    memcpy(boot_phys_to_virt(ramdisk_addr), android_bootconfig_magic,
           strlen(android_bootconfig_magic));
    ramdisk_addr += strlen(android_bootconfig_magic);

    printf("[%s] bootconfig: %u bytes behind the ramdisk\n", TAG, bootconfig_size);
}

int load_bootconfig_v4(void) {
    static char board_text[BOOTCONFIG_MAX_SIZE];
    size_t len;

    /* board parameters first, so that what the bootloader decides is listed after them */
    len = board_bootconfig(board_text, sizeof(board_text));
    if (len) {
        bootconfig_add(board_text, len);
    }

    extract_bootconfig();

    append_bootconfig_to_ramdisk();

    return 0;
}

static void boot_hdr_dump_v4(struct boot_img_hdr_v4 *b_hdr, struct boot_img_hdr_v4 *ib_hdr) {
    if (!b_hdr) {
        return;
    }

    if (ib_hdr) {
        printf("\n  ## Init Boot Header Info ##\n");
        printf("%-14s: 0x%X\n", "ram_size", ib_hdr->ramdisk_size);
    }

    printf("\n  ## Boot Header Info ##\n");
    printf("%-14s: %.8s\n", "MAGIC", b_hdr->magic);
    printf("%-14s: 0x%X\n", "kernel_size", b_hdr->kernel_size);
    printf("%-14s: 0x%X\n", "ram_size", b_hdr->ramdisk_size);
    printf("%-14s: 0x%X\n", "hdr_size", b_hdr->header_size);
    printf("%-14s: %d\n", "hdr_ver", b_hdr->header_version);
}

static void vendor_boot_hdr_dump_v4(struct vendor_boot_img_hdr_v4 *vb_hdr) {
    if (!vb_hdr) {
        return;
    }

    printf("\n  ## Vendor Boot Header Info ##\n");
    printf("%-14s: %.8s\n", "MAGIC", vb_hdr->magic);
    printf("%-14s: %d\n", "vhdr_ver", vb_hdr->header_version);
    printf("%-14s: 0x%X\n", "page_size", vb_hdr->page_size);
    printf("%-14s: 0x%X\n", "vnd_ram_size", vb_hdr->vendor_ramdisk_size);
    printf("%-14s: 0x%X\n", "vhdr_size", vb_hdr->header_size);
    printf("%-14s: 0x%X\n", "dtb_size", vb_hdr->dtb_size);
    if (vb_hdr->header_version >= 4) {
        printf("%-14s: 0x%X\n", "Vram_tlb_size", vb_hdr->vendor_ramdisk_table_size);
        printf("%-14s: 0x%X\n", "Vram_ent_num", vb_hdr->vendor_ramdisk_table_entry_num);
        printf("%-14s: 0x%X\n", "Vram_ent_size", vb_hdr->vendor_ramdisk_table_entry_size);
        printf("%-14s: 0x%X\n", "Bootconf_size", vb_hdr->bootconfig_size);
    }
    printf("\n");
}

static bool ramdisk_fits(uint32_t size) {
    if (ramdisk_addr + size > ramdisk_base + RAMDISK_MAX_SIZE) {
        printf("[%s] ramdisks do not fit in 0x%lX bytes\n", TAG, RAMDISK_MAX_SIZE);
        return false;
    }
    return true;
}

static int do_scatter_load_boot_v3(int argc, const console_cmd_args *argv) {
    uint64_t boot_addr, vendor_boot_addr, kernel_addr;
    struct boot_img_hdr_v3 *b_hdr;
    struct vendor_boot_img_hdr_v3 *vb_hdr;
    uint64_t kernel_offset, boot_ramdisk_offset, vendor_ramdisk_offset;

    boot_addr = argv[1].u;
    kernel_addr = argv[2].u;
    ramdisk_base = argv[3].u;
    ramdisk_addr = ramdisk_base;
    vendor_boot_addr = argv[6].u;

    b_hdr = boot_phys_to_virt(boot_addr);
    vb_hdr = boot_phys_to_virt(vendor_boot_addr);

    if (vb_hdr->header_version != 3) {
        printf("\nerror: Unknown Android vendor bootimage (ver:%d)\n", vb_hdr->header_version);
        return -1;
    }

    kernel_offset = BOOT_IMAGE_HEADER_V3_PAGESIZE;
    boot_ramdisk_offset = kernel_offset + BOOT_ALIGN(b_hdr->kernel_size);
    vendor_ramdisk_offset = VND_BOOT_ALIGN(vb_hdr->header_size);

    if (b_hdr->kernel_size == 0) {
        printf("Boot Image Invalid - No Kernel found\n");
        return -1;
    }
    if (kernel_addr) {
        COPY_BOOT("kernel", kernel_offset, kernel_addr, b_hdr->kernel_size);
    }

    if (!ramdisk_fits(vb_hdr->vendor_ramdisk_size)) {
        return -1;
    }
    COPY_VNDBOOT("vendor ramdisk", vendor_ramdisk_offset, ramdisk_addr,
                 vb_hdr->vendor_ramdisk_size);
    ramdisk_addr += vb_hdr->vendor_ramdisk_size;

    if (!ramdisk_fits(b_hdr->ramdisk_size)) {
        return -1;
    }
    COPY_BOOT("ramdisk", boot_ramdisk_offset, ramdisk_addr, b_hdr->ramdisk_size);
    ramdisk_addr += b_hdr->ramdisk_size;

    return 0;
}

static int do_scatter_load_boot_v4(int argc, const console_cmd_args *argv) {
    uint64_t boot_addr, vendor_boot_addr, kernel_addr, init_boot_addr;
    struct boot_img_hdr_v4 *b_hdr, *ib_hdr;
    struct vendor_boot_img_hdr_v4 *vb_hdr;
    unsigned int ramdisk_idx = 0;
    struct vendor_ramdisk_table_v4 *entry;
    uint64_t vendor_offset, kernel_offset, ramdisk_offset;

    boot_addr = argv[1].u;
    kernel_addr = argv[2].u;
    ramdisk_base = argv[3].u;
    ramdisk_addr = ramdisk_base;
    vendor_boot_addr = argv[6].u;
    init_boot_addr = argv[7].u;

    b_hdr = boot_phys_to_virt(boot_addr);
    vb_hdr = boot_phys_to_virt(vendor_boot_addr);
    ib_hdr = init_boot_addr ? boot_phys_to_virt(init_boot_addr) : NULL;

    if (vb_hdr->header_version != 4) {
        printf("\nerror: Unknown Android vendor bootimage (ver:%d)\n", vb_hdr->header_version);
        return -1;
    }
    if (vb_hdr->vendor_ramdisk_table_entry_num &&
        vb_hdr->vendor_ramdisk_table_entry_size != sizeof(struct vendor_ramdisk_table_v4)) {
        printf("\nerror: vendor ramdisk table entry size 0x%X\n",
               vb_hdr->vendor_ramdisk_table_entry_size);
        return -1;
    }

    vendor_offset = VND_BOOT_ALIGN(vb_hdr->header_size);
    kernel_offset = BOOT_ALIGN(b_hdr->header_size);

    /* Load Kernel binary */
    if (b_hdr->kernel_size == 0) {
        printf("[%s] Boot Image Invalid - No Kernel found\n", TAG);
        return -1;
    }
    if (kernel_addr) {
        COPY_BOOT("kernel", kernel_offset, kernel_addr, b_hdr->kernel_size);
    }

    /* Vendor Boot Ramdisk: every fragment of the table, in table order */
    entry = (struct vendor_ramdisk_table_v4 *)((uint8_t *)vb_hdr
                                               + VND_BOOT_ALIGN(vb_hdr->header_size)
                                               + VND_BOOT_ALIGN(vb_hdr->vendor_ramdisk_size)
                                               + VND_BOOT_ALIGN(vb_hdr->dtb_size));

    for (ramdisk_idx = 0; ramdisk_idx < vb_hdr->vendor_ramdisk_table_entry_num; ramdisk_idx++) {
        char ramdisk_name[VENDOR_RAMDISK_NAME_SIZE + 1];

        if (entry[ramdisk_idx].ramdisk_name[0] == 0) {
            snprintf(ramdisk_name, sizeof(ramdisk_name), "vendor ramdisk%u", ramdisk_idx);
        } else {
            snprintf(ramdisk_name, sizeof(ramdisk_name), "%.32s",
                     entry[ramdisk_idx].ramdisk_name);
        }

        if ((uint64_t)entry[ramdisk_idx].ramdisk_offset + entry[ramdisk_idx].ramdisk_size >
            vb_hdr->vendor_ramdisk_size ||
            !ramdisk_fits(entry[ramdisk_idx].ramdisk_size)) {
            printf("[%s] vendor ramdisk %u is out of range\n", TAG, ramdisk_idx);
            return -1;
        }

        COPY_VNDBOOT(ramdisk_name, vendor_offset + entry[ramdisk_idx].ramdisk_offset,
                     ramdisk_addr, entry[ramdisk_idx].ramdisk_size);
        ramdisk_addr += entry[ramdisk_idx].ramdisk_size;
    }

    /* A vendor_boot without a table still has one ramdisk. */
    if (vb_hdr->vendor_ramdisk_table_entry_num == 0 && vb_hdr->vendor_ramdisk_size) {
        if (!ramdisk_fits(vb_hdr->vendor_ramdisk_size)) {
            return -1;
        }
        COPY_VNDBOOT("vendor ramdisk", vendor_offset, ramdisk_addr, vb_hdr->vendor_ramdisk_size);
        ramdisk_addr += vb_hdr->vendor_ramdisk_size;
    }

    /* Generic ramdisk: init_boot when the device has one, then whatever boot carries */
    if (ib_hdr && ib_hdr->ramdisk_size) {
        if (!ramdisk_fits(ib_hdr->ramdisk_size)) {
            return -1;
        }
        ramdisk_offset = BOOT_ALIGN(ib_hdr->header_size) + BOOT_ALIGN(ib_hdr->kernel_size);
        COPY_INIT_BOOT("ramdisk (init)", ramdisk_offset, ramdisk_addr, ib_hdr->ramdisk_size);
        ramdisk_addr += ib_hdr->ramdisk_size;
    }
    if (b_hdr->ramdisk_size) {
        if (!ramdisk_fits(b_hdr->ramdisk_size)) {
            return -1;
        }
        ramdisk_offset = BOOT_ALIGN(b_hdr->header_size) + BOOT_ALIGN(b_hdr->kernel_size);
        COPY_BOOT("ramdisk", ramdisk_offset, ramdisk_addr, b_hdr->ramdisk_size);
        ramdisk_addr += b_hdr->ramdisk_size;
    }

    boot_hdr_dump_v4(b_hdr, ib_hdr);
    vendor_boot_hdr_dump_v4(vb_hdr);
    return 0;
}

unsigned int get_ramdisk_size_v4(void) {
    return ramdisk_addr - ramdisk_base;
}

/*
 * argv: [1] boot image, [2] kernel, [3] ramdisk, [4] dtb, [5] recovery dtbo (unused),
 *       [6] vendor_boot image, [7] init_boot image (0 when absent). Physical addresses.
 */
int cmd_scatter_load_boot(int argc, const console_cmd_args *argv) {
    struct boot_img_hdr_v4 *b_hdr;

    if (argc != 8) {
        goto usage;
    }

    b_hdr = boot_phys_to_virt(argv[1].u);

    if (memcmp(b_hdr->magic, BOOT_MAGIC, BOOT_MAGIC_SIZE) != 0) {
        printf("\nerror: Android bootimage file format is different\n");
        return -1;
    }

    bootconfig_ptr = 0;
    cmd_ptr = 0;

    printf("Android BootImage version: %d\n", b_hdr->header_version);
    switch (b_hdr->header_version) {
        case 3:
            return do_scatter_load_boot_v3(argc, argv);
        case 4:
            return do_scatter_load_boot_v4(argc, argv);
        default:
            printf("\nerror: Unknown version\n");
            return -1;
    }

usage:
    printf("scatter_load_boot {boot addr} {kernel addr} {ramdisk addr} {dtb addr} "
           "{recovery dtbo addr} {vendor_boot addr} {init_boot addr}\n");
    return -1;
}

STATIC_COMMAND_START
STATIC_COMMAND("scatter_load_boot", "scatter_load kernel, ramdisk from boot images in memory", &cmd_scatter_load_boot)
STATIC_COMMAND_END(scatter_load_boot);
