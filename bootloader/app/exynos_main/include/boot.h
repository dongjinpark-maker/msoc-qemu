/*
 * Shared between the files of the boot flow (app/exynos_main).
 */
#pragma once

#include <bootimg.h>
#include <lk/console_cmd.h>
#include <stddef.h>
#include <stdint.h>

#define BUFFER_SIZE         8192    /* kernel command line while it is being built */
#define BOOTCONFIG_MAX_SIZE 32768   /* the kernel accepts bootconfig text below 32 KiB */

#define AVB_CMD_MAX_SIZE    2048
#define AVB_VBS_MAX_SIZE    64

/* The device tree being prepared for the kernel, at DT_BASE. */
extern void *fdt_dtb;

/* cmd_boot.c */
int cmd_boot(int argc, const console_cmd_args *argv);
int load_boot_images(void);
int set_fdt_bootargs(const char *bootargs);
const char *get_fdt_bootargs(void);

/* cmd_scatter_load_boot.c */
int cmd_scatter_load_boot(int argc, const console_cmd_args *argv);
void get_bootargs_from_boot(char *bootargs, size_t len, struct boot_img_hdr_v4 *b_hdr,
                            struct vendor_boot_img_hdr_v4 *vb_hdr);
int load_bootconfig_v4(void);
unsigned int get_ramdisk_size_v4(void);

/*
 * avb_main.c
 * Verifies the images of the slot. Returns 0 when they verify (an AvbSlotVerifyResult
 * otherwise). Writes the androidboot.vbmeta.* words into cmdline and appends the colour to
 * verifiedbootstate.
 */
uint32_t avb_main(const char *suffix, char *cmdline, char *verifiedbootstate,
                  uint32_t recovery_mode);

/*
 * avb_ops.c
 * Tell libavb which images are already in memory (full partition name, physical base, bytes
 * read so far, bytes reserved).
 */
void avb_preload_reset(void);
void avb_preload_add(const char *part_name, unsigned long base, uint64_t loaded, uint64_t max);
