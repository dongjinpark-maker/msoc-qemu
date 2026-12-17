/*
 * Verified boot step of the boot flow: runs libavb over the images of the slot and turns
 * the result into the words Android expects from the bootloader.
 *
 * Follows avb_main() of the Exynos850 LK: same arguments, same place in cmd_boot(). The
 * boot state colours: orange when the device is unlocked (nothing is enforced), green when
 * it is locked and everything verifies against the compiled-in key, red otherwise.
 *
 * Not done here yet: storing rollback indexes, and telling a secure world what was booted
 * (Exynos passes the root of trust to its EL3/LDFW through SMCs).
 *
 * pvmfw is verified here too when it was loaded (pvmfw.c); its DICE certificate takes the
 * vbmeta digest of the slot as part of its code measurement.
 */
#include <boot.h>

#include <libavb/libavb.h>
#include <part.h>
#include <platform.h>
#include <stdio.h>
#include <string.h>
#include <target/board.h>

extern AvbOps boot_avb_ops;

static struct boot_rot rot;

const struct boot_rot *avb_boot_rot(void) {
    return &rot;
}

/* 64 hex digits after "key=" in AVB's command line */
static bool cmdline_digest(const char *cmdline, const char *key, uint8_t out[32]) {
    const char *v = strstr(cmdline, key);

    if (!v) {
        return false;
    }
    v += strlen(key);
    for (int i = 0; i < 32; i++) {
        uint8_t b = 0;

        for (int j = 0; j < 2; j++) {
            const char c = v[2 * i + j];

            b <<= 4;
            if (c >= '0' && c <= '9') {
                b |= c - '0';
            } else if (c >= 'a' && c <= 'f') {
                b |= c - 'a' + 10;
            } else {
                return false;
            }
        }
        out[i] = b;
    }
    return true;
}

/* com.android.build.boot.security_patch ("YYYY-MM-DD") of the slot's vbmeta structs, as YYYYMMDD */
static uint32_t boot_patchlevel(const AvbSlotVerifyData *data) {
    static const char key[] = "com.android.build.boot.security_patch";

    for (size_t i = 0; i < data->num_vbmeta_images; i++) {
        size_t len = 0;
        const char *v = avb_property_lookup(data->vbmeta_images[i].vbmeta_data,
                                            data->vbmeta_images[i].vbmeta_size, key,
                                            sizeof(key) - 1, &len);

        if (v && len == 10 && v[4] == '-' && v[7] == '-') {
            uint32_t n = 0;

            for (size_t k = 0; k < len; k++) {
                if (v[k] != '-') {
                    n = n * 10 + (uint32_t)(v[k] - '0');
                }
            }
            return n;
        }
    }
    return 0;
}

uint32_t avb_main(const char *suffix, char *cmdline, char *verifiedbootstate,
                  uint32_t recovery_mode) {
    const char *requested[6];
    char name[40];
    int n = 0;
    AvbSlotVerifyData *data = NULL;
    AvbSlotVerifyFlags flags = AVB_SLOT_VERIFY_FLAGS_NONE;
    AvbSlotVerifyResult ret;
    const bool unlocked = !get_lock_state();
    const lk_time_t start = current_time();

    /* the images this bootloader loads and runs; the rest of vbmeta is for Android to check */
    requested[n++] = "boot";
    snprintf(name, sizeof(name), "init_boot%s", suffix);
    if (part_get(name)) {
        requested[n++] = "init_boot";
    }
    requested[n++] = "vendor_boot";
    if (pvmfw_is_loaded()) {
        requested[n++] = "pvmfw";   /* handed to pKVM, see pvmfw.c */
    }
    requested[n] = NULL;

    if (unlocked) {
        flags |= AVB_SLOT_VERIFY_FLAGS_ALLOW_VERIFICATION_ERROR;
    }

    ret = avb_slot_verify(&boot_avb_ops, requested, suffix, flags,
                          AVB_HASHTREE_ERROR_MODE_RESTART_AND_INVALIDATE, &data);

    printf("AVB: suffix[%s] %s, device %s (%u ms)\n", suffix, avb_slot_verify_result_to_string(ret),
           unlocked ? "unlocked" : "locked", (unsigned)(current_time() - start));

    if (data) {
        uint8_t digest[AVB_SHA256_DIGEST_SIZE];

        if (data->cmdline) {
            strlcpy(cmdline, data->cmdline, AVB_CMD_MAX_SIZE);
        }
        /* the same digest Android gets as androidboot.vbmeta.digest */
        avb_slot_verify_data_calculate_vbmeta_digest(data, AVB_DIGEST_TYPE_SHA256, digest);
        pvmfw_set_verification(ret == AVB_SLOT_VERIFY_RESULT_OK, digest);

        rot.locked = !unlocked;
        rot.verified_boot_state = unlocked ? 2 : (ret == AVB_SLOT_VERIFY_RESULT_OK ? 0 : 3);
        rot.boot_patchlevel = boot_patchlevel(data);
        rot.valid = data->cmdline &&
                    cmdline_digest(data->cmdline, "androidboot.vbmeta.digest=", rot.vbmeta_digest) &&
                    cmdline_digest(data->cmdline, "androidboot.vbmeta.public_key_digest=",
                                   rot.key_digest);
        avb_slot_verify_data_free(data);
    } else {
        pvmfw_set_verification(false, NULL);
    }

    if (unlocked) {
        strlcat(verifiedbootstate, "orange", AVB_VBS_MAX_SIZE);
    } else if (ret == AVB_SLOT_VERIFY_RESULT_OK) {
        strlcat(verifiedbootstate, "green", AVB_VBS_MAX_SIZE);
    } else {
        strlcat(verifiedbootstate, "red", AVB_VBS_MAX_SIZE);
    }

    return ret;
}
