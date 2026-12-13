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
 */
#include <boot.h>

#include <libavb/libavb.h>
#include <part.h>
#include <platform.h>
#include <stdio.h>
#include <string.h>
#include <target/board.h>

extern AvbOps boot_avb_ops;

uint32_t avb_main(const char *suffix, char *cmdline, char *verifiedbootstate,
                  uint32_t recovery_mode) {
    const char *requested[4];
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
    requested[n] = NULL;

    if (unlocked) {
        flags |= AVB_SLOT_VERIFY_FLAGS_ALLOW_VERIFICATION_ERROR;
    }

    ret = avb_slot_verify(&boot_avb_ops, requested, suffix, flags,
                          AVB_HASHTREE_ERROR_MODE_RESTART_AND_INVALIDATE, &data);

    printf("AVB: suffix[%s] %s, device %s (%u ms)\n", suffix, avb_slot_verify_result_to_string(ret),
           unlocked ? "unlocked" : "locked", (unsigned)(current_time() - start));

    if (data) {
        if (data->cmdline) {
            strlcpy(cmdline, data->cmdline, AVB_CMD_MAX_SIZE);
        }
        avb_slot_verify_data_free(data);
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
