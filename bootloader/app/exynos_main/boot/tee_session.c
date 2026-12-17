/*
 * One session with the TEE before the kernel starts, as an Android bootloader on a Trusty
 * device has: AOSP's ql-tipc (lib/ql_tipc) over FF-A to Trusty, a secure partition under
 * Hafnium.
 *
 *   hwbcc         the DICE artifacts of this boot stage (CDIs and the chain from the UDS the
 *                 TEE holds); pvmfw's certificate is derived from them (pvmfw.c)
 *   secretkeeper  the public key of the Secretkeeper TA, a new one at every boot; it goes to
 *                 the VM reference DT of pvmfw and to /avf/reference of the kernel's DT
 *                 (system/secretkeeper README, "Bootloader")
 *   keymaster     the root of trust for the TEE's KeyMint (legacy SetBootParams and
 *                 ConfigureBootPatchlevel, accepted once each before Android's HAL configures
 *                 the TA): verified boot state, lock state, the vbmeta digest and key digest
 *                 Android gets too, the boot patch level. As AOSP's HAL does, the Verified Boot
 *                 key is 32 zero bytes when the device is unlocked (VTS 16 and later).
 *   hwbcc         deprivilege: no later normal-world client gets DICE artifacts
 *
 * Then everything is given back: channels closed, the IPC device shut down and its shared
 * page reclaimed, the FF-A RX/TX buffers unmapped. The normal world's FF-A version is fixed by
 * the first call; ql-tipc asks for 1.2, the version pKVM asks for when it initialises
 * (patches/trusty-external-trusty-bootloader). Nothing else of the normal world's FF-A state
 * outlives the session.
 *
 * A TA whose port is not there yet is asked again for a short while: Trusty publishes the
 * ports as its apps start.
 */
#include "tee_session.h"

#include <kernel/thread.h>
#include <platform.h>
#include <stdio.h>
#include <string.h>
#include <trusty/hwbcc.h>
#include <trusty/keymaster.h>
#include <trusty/secretkeeper.h>
#include <trusty/trusty_dev.h>
#include <trusty/trusty_ipc.h>

#define CONNECT_TRIES   50      /* 10 ms apart */

typedef int (*tipc_init_fn)(struct trusty_ipc_dev *dev);

static int connect_retry(tipc_init_fn init, struct trusty_ipc_dev *dev, const char *what) {
    int rc = -1;

    for (int i = 0; i < CONNECT_TRIES; i++) {
        rc = init(dev);
        if (rc == TRUSTY_ERR_NONE) {
            return 0;
        }
        thread_sleep(10);
    }
    printf("tee: no %s service (%d)\n", what, rc);
    return rc;
}

static void send_keymint_boot(struct trusty_ipc_dev *idev, const struct tee_keymint_boot *km,
                              struct tee_boot_info *info) {
    static const uint8_t zero[32];
    const struct boot_rot *rot = km->rot;
    int rc;

    if (!rot || !rot->valid) {
        printf("tee: no root of trust from AVB for KeyMint\n");
        return;
    }
    if (connect_retry(km_tipc_init, idev, "KeyMint") != 0) {
        return;
    }
    rc = trusty_set_boot_params(km->os_version, km->os_patchlevel,
                                (keymaster_verified_boot_t)rot->verified_boot_state, rot->locked,
                                rot->locked ? rot->key_digest : zero, 32, rot->vbmeta_digest, 32);
    if (rc == 0) {
        rc = trusty_configure_boot_patchlevel(rot->boot_patchlevel);
    }
    if (rc) {
        printf("tee: KeyMint refused the root of trust (%d)\n", rc);
    } else {
        info->keymint_rot = true;
        printf("tee: KeyMint root of trust: state %u, %s, boot patch level %u\n",
               rot->verified_boot_state, rot->locked ? "locked" : "unlocked",
               rot->boot_patchlevel);
    }
    km_tipc_shutdown();
}

int tee_boot_session(struct tee_boot_info *info, bool want_secretkeeper,
                     const struct tee_keymint_boot *km) {
    static struct trusty_dev tdev;
    struct trusty_ipc_dev *idev = NULL;
    const lk_time_t start = current_time();
    int rc;

    memset(info, 0, sizeof(*info));

    rc = trusty_dev_init(&tdev, NULL);
    if (rc) {
        printf("tee: no Trusty device (%d)\n", rc);
        return rc;
    }
    rc = trusty_ipc_dev_create(&idev, &tdev, 4096);
    if (rc) {
        printf("tee: no IPC device (%d)\n", rc);
        trusty_dev_shutdown(&tdev);
        return rc;
    }

    if (connect_retry(hwbcc_tipc_init, idev, "hwbcc") == 0) {
        rc = hwbcc_get_dice_artifacts(0, info->dice_handover, sizeof(info->dice_handover),
                                      &info->dice_handover_size);
        if (rc) {
            printf("tee: hwbcc gave no DICE artifacts (%d)\n", rc);
            info->dice_handover_size = 0;
        }
    }

    if (want_secretkeeper && connect_retry(secretkeeper_tipc_init, idev, "Secretkeeper") == 0) {
        rc = secretkeeper_get_identity(sizeof(info->secretkeeper_key), info->secretkeeper_key,
                                       &info->secretkeeper_key_size);
        if (rc) {
            printf("tee: Secretkeeper gave no identity (%d)\n", rc);
            info->secretkeeper_key_size = 0;
        }
        secretkeeper_tipc_shutdown();
    }

    if (km) {
        send_keymint_boot(idev, km, info);
    }

    /* asked even when the artifacts did not come, so that nobody else gets them later */
    rc = hwbcc_ns_deprivilege();
    if (rc) {
        printf("tee: hwbcc deprivilege failed (%d)\n", rc);
    }
    hwbcc_tipc_shutdown();

    trusty_ipc_dev_shutdown(idev);
    trusty_dev_shutdown(&tdev);

    printf("tee: DICE artifacts %zu bytes, Secretkeeper key %zu bytes (%u ms)\n",
           info->dice_handover_size, info->secretkeeper_key_size,
           (unsigned)(current_time() - start));
    return info->dice_handover_size ? 0 : -1;
}
