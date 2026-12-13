/*
 * Android boot image headers, versions 3 and 4 (layout defined by AOSP,
 * system/tools/mkbootimg/include/bootimg/bootimg.h). Type names follow the Exynos850 LK.
 */
#pragma once

#include <lk/compiler.h>
#include <stdint.h>

#define BOOT_MAGIC                      "ANDROID!"
#define BOOT_MAGIC_SIZE                 8
#define BOOT_ARGS_SIZE                  512
#define BOOT_EXTRA_ARGS_SIZE            1024
#define BOOT_IMAGE_HEADER_V3_PAGESIZE   4096
#define BOOT_IMAGE_HEADER_V4_PAGESIZE   4096

#define VENDOR_BOOT_MAGIC               "VNDRBOOT"
#define VENDOR_BOOT_MAGIC_SIZE          8
#define VENDOR_BOOT_ARGS_SIZE           2048
#define VENDOR_BOOT_NAME_SIZE           16

#define VENDOR_RAMDISK_TYPE_NONE        0
#define VENDOR_RAMDISK_TYPE_PLATFORM    1
#define VENDOR_RAMDISK_TYPE_RECOVERY    2
#define VENDOR_RAMDISK_TYPE_DLKM        3
#define VENDOR_RAMDISK_NAME_SIZE        32
#define VENDOR_RAMDISK_TABLE_ENTRY_BOARD_ID_SIZE 16

/* boot and init_boot partitions */
struct boot_img_hdr_v3 {
    uint8_t magic[BOOT_MAGIC_SIZE];
    uint32_t kernel_size;
    uint32_t ramdisk_size;
    uint32_t os_version;
    uint32_t header_size;
    uint32_t reserved[4];
    uint32_t header_version;
    uint8_t cmdline[BOOT_ARGS_SIZE + BOOT_EXTRA_ARGS_SIZE];
} __PACKED;

struct boot_img_hdr_v4 {
    uint8_t magic[BOOT_MAGIC_SIZE];
    uint32_t kernel_size;
    uint32_t ramdisk_size;
    uint32_t os_version;
    uint32_t header_size;
    uint32_t reserved[4];
    uint32_t header_version;
    uint8_t cmdline[BOOT_ARGS_SIZE + BOOT_EXTRA_ARGS_SIZE];
    uint32_t signature_size;
} __PACKED;

/* vendor_boot partition */
struct vendor_boot_img_hdr_v3 {
    uint8_t magic[VENDOR_BOOT_MAGIC_SIZE];
    uint32_t header_version;
    uint32_t page_size;
    uint32_t kernel_addr;
    uint32_t ramdisk_addr;
    uint32_t vendor_ramdisk_size;
    uint8_t cmdline[VENDOR_BOOT_ARGS_SIZE];
    uint32_t tags_addr;
    uint8_t name[VENDOR_BOOT_NAME_SIZE];
    uint32_t header_size;
    uint32_t dtb_size;
    uint64_t dtb_addr;
} __PACKED;

struct vendor_boot_img_hdr_v4 {
    uint8_t magic[VENDOR_BOOT_MAGIC_SIZE];
    uint32_t header_version;
    uint32_t page_size;
    uint32_t kernel_addr;
    uint32_t ramdisk_addr;
    uint32_t vendor_ramdisk_size;
    uint8_t cmdline[VENDOR_BOOT_ARGS_SIZE];
    uint32_t tags_addr;
    uint8_t name[VENDOR_BOOT_NAME_SIZE];
    uint32_t header_size;
    uint32_t dtb_size;
    uint64_t dtb_addr;
    uint32_t vendor_ramdisk_table_size;
    uint32_t vendor_ramdisk_table_entry_num;
    uint32_t vendor_ramdisk_table_entry_size;
    uint32_t bootconfig_size;
} __PACKED;

struct vendor_ramdisk_table_v4 {
    uint32_t ramdisk_size;
    uint32_t ramdisk_offset;
    uint32_t ramdisk_type;
    uint8_t ramdisk_name[VENDOR_RAMDISK_NAME_SIZE];
    uint32_t board_id[VENDOR_RAMDISK_TABLE_ENTRY_BOARD_ID_SIZE];
} __PACKED;

STATIC_ASSERT(sizeof(struct boot_img_hdr_v3) == 1580);
STATIC_ASSERT(sizeof(struct boot_img_hdr_v4) == 1584);
STATIC_ASSERT(sizeof(struct vendor_boot_img_hdr_v3) == 2112);
STATIC_ASSERT(sizeof(struct vendor_boot_img_hdr_v4) == 2128);
STATIC_ASSERT(sizeof(struct vendor_ramdisk_table_v4) == 108);
