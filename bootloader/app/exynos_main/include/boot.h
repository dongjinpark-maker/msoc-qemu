/*
 * Shared between the files of the boot flow (app/exynos_main).
 */
#pragma once

#include <bootimg.h>
#include <lk/console_cmd.h>
#include <stdbool.h>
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
 * The root of trust avb_main() found, as the TEE's KeyMint takes it (tee_session.c). The two
 * digests are those of AVB's command line, the values Android gets as ro.boot.vbmeta.*.
 */
struct boot_rot {
    bool valid;
    bool locked;
    uint32_t verified_boot_state;   /* KeyMint: 0 verified (green), 1 self-signed (yellow),
                                       2 unverified (orange), 3 failed (red) */
    uint8_t vbmeta_digest[32];      /* androidboot.vbmeta.digest */
    uint8_t key_digest[32];         /* androidboot.vbmeta.public_key_digest */
    uint32_t boot_patchlevel;       /* YYYYMMDD, vbmeta property com.android.build.boot.security_patch */
};
const struct boot_rot *avb_boot_rot(void);

/*
 * avb_ops.c
 * Tell libavb which images are already in memory (full partition name, physical base, bytes
 * read so far, bytes reserved).
 */
void avb_preload_reset(void);
void avb_preload_add(const char *part_name, unsigned long base, uint64_t loaded, uint64_t max);

/*
 * pvmfw.c
 * The pvmfw image is read by load_boot_images(), verified by avb_main(), and handed to pKVM
 * by pvmfw_prepare() and pvmfw_fixup_fdt() (a reserved-memory node).
 */
void pvmfw_image_loaded(void);
bool pvmfw_is_loaded(void);
/* AVB's verdict on the slot and its vbmeta digest (SHA-256), NULL when there is none */
void pvmfw_set_verification(bool ok, const uint8_t digest[32]);
/* the TEE's DICE handover to derive from (size 0: the TEE gave none, pvmfw is not handed over) */
void pvmfw_set_dice_handover(const uint8_t *handover, size_t size);
/* the root-of-trust words given to Android (AVB's command line, the verifiedbootstate word) */
void pvmfw_set_root_of_trust(const char *avb_cmdline, const char *verifiedbootstate);
/* Secretkeeper's identity (COSE_Key) for the VM reference DT; size 0: none */
void pvmfw_set_secretkeeper_key(const uint8_t *key, size_t size);
int pvmfw_prepare(bool locked);
int pvmfw_fixup_fdt(void *fdt);
