/*
 * DICE handover for pvmfw, made on the host with open-dice (the reference implementation the
 * Trusty tree carries in external/open-dice, Android profile, Ed25519).
 *
 * pvmfw expects its loader to append an AndroidDiceHandover to its configuration data
 * (packages/modules/Virtualization/guest/pvmfw/README.md, "Virtual Platform DICE Chain
 * Handover"):
 *
 *   PvmfwDiceHandover = { 1: CDI_Attest, 2: CDI_Seal, 3: DiceCertChain }
 *
 * On a device the chain starts at the Unique Device Secret (UDS) of the hardware and grows by
 * one certificate per boot stage up to the pvmfw loader. Here it is one layer on top of a
 * fixed, public test UDS, made for the development path where AVF loads pvmfw from the file
 * named by the property hypervisor.pvmfw.path. It is not secret and identifies no device.
 * When the boot stages derive DICE from the RoT model, this program goes away.
 *
 * The layer: code = SHA-512 of pvmfw.bin (what the loader hands over to), configuration =
 * an Android config descriptor naming the loader, with component and security version 1 (the
 * profile open-dice writes, android.18, requires the security version: without it the RKP
 * VTS's checker, hwtrust, drops the whole descriptor of the first certificate) and the RKP VM
 * marker, authority = zero (no key list yet), mode = debug or normal as asked (normal only when verified boot is enforced,
 * i.e. a locked device), hidden = zero.
 *
 * The RKP VM marker: AVF requires it in every certificate of the vendor's stages up to the one
 * handed to pvmfw (packages/modules/Virtualization/docs/vm_remote_attestation.md, "RKP VM
 * marker"); pvmfw adds its own when it starts the RKP VM or the Trusty security VM. The RKP
 * HAL VTS wants at least two continuous to the leaf in the chain of the AVF instance.
 *
 * Usage: dice_handover <pvmfw.bin> <out> debug|normal [<vbmeta digest> <AVB public key>]
 *
 * With the two last arguments it makes what the bootloader makes when it loads pvmfw
 * (bootloader/app/exynos_main/boot/pvmfw.c): code = SHA-512 of pvmfw.bin followed by the
 * vbmeta digest (hex, as in androidboot.vbmeta.digest), authority = SHA-512 of the AVB public
 * key (a file in libavb's format). scripts/pvmfw_dice_check.sh compares the two.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <openssl/sha.h>

#include "dice/android.h"
#include "dice/cbor_writer.h"
#include "dice/dice.h"
#include "dice/ops.h"

#define BUF_SIZE 8192

static int read_file(const char *path, uint8_t **data, size_t *size) {
    FILE *f = fopen(path, "rb");
    long len;

    if (!f || fseek(f, 0, SEEK_END) || (len = ftell(f)) < 0 || fseek(f, 0, SEEK_SET)) {
        if (f) {
            fclose(f);
        }
        return -1;
    }
    *data = malloc(len ? len : 1);
    *size = (size_t)len;
    if (!*data || fread(*data, 1, *size, f) != *size) {
        fclose(f);
        return -1;
    }
    fclose(f);
    return 0;
}

int main(int argc, char **argv) {
    static const char uds_label[] = "msoc test UDS for the pvmfw development path, public";
    uint8_t digest[SHA512_DIGEST_LENGTH];
    uint8_t uds[DICE_CDI_SIZE];
    uint8_t config[256], handover[BUF_SIZE], next[BUF_SIZE];
    size_t config_size, next_size;
    uint8_t *image;
    size_t image_size;
    DiceInputValues in;
    struct CborOut out;

    if ((argc != 4 && argc != 6) || (strcmp(argv[3], "debug") && strcmp(argv[3], "normal"))) {
        fprintf(stderr, "usage: %s <pvmfw.bin> <out> debug|normal [<vbmeta digest> <AVB key>]\n",
                argv[0]);
        return 2;
    }
    if (read_file(argv[1], &image, &image_size)) {
        fprintf(stderr, "cannot read %s\n", argv[1]);
        return 1;
    }

    /*
     * Handover of the UDS stage: both CDIs are the UDS and there is no chain yet. open-dice
     * then starts the chain with the public key derived from the UDS (UDS_Pub) and adds the
     * certificate of the next layer: [ UDS_Pub, cert(loader) ].
     */
    SHA512((const uint8_t *)uds_label, sizeof(uds_label) - 1, digest);
    memcpy(uds, digest, sizeof(uds));
    CborOutInit(handover, sizeof(handover), &out);
    CborWriteMap(2, &out);
    CborWriteInt(1, &out);
    CborWriteBstr(DICE_CDI_SIZE, uds, &out);
    CborWriteInt(2, &out);
    CborWriteBstr(DICE_CDI_SIZE, uds, &out);
    if (CborOutOverflowed(&out)) {
        fprintf(stderr, "handover buffer too small\n");
        return 1;
    }
    const size_t handover_size = CborOutSize(&out);

    /* one layer: the pvmfw loader */
    const DiceAndroidConfigValues cfg = {
        .configs = DICE_ANDROID_CONFIG_COMPONENT_NAME | DICE_ANDROID_CONFIG_COMPONENT_VERSION |
                   DICE_ANDROID_CONFIG_SECURITY_VERSION | DICE_ANDROID_CONFIG_RKP_VM_MARKER,
        .component_name = "msoc_pvmfw_loader",
        .component_version = 1,
        .security_version = 1,
    };
    if (DiceAndroidFormatConfigDescriptor(&cfg, sizeof(config), config, &config_size) !=
        kDiceResultOk) {
        fprintf(stderr, "config descriptor failed\n");
        return 1;
    }
    memset(&in, 0, sizeof(in));
    if (argc == 6) {
        uint8_t vbmeta_digest[32];
        uint8_t *key;
        size_t key_size;
        SHA512_CTX ctx;

        for (int i = 0; i < 32; i++) {
            if (strlen(argv[4]) != 64 || sscanf(argv[4] + 2 * i, "%2hhx", &vbmeta_digest[i]) != 1) {
                fprintf(stderr, "vbmeta digest: 64 hex digits\n");
                return 2;
            }
        }
        if (read_file(argv[5], &key, &key_size)) {
            fprintf(stderr, "cannot read %s\n", argv[5]);
            return 1;
        }
        SHA512_Init(&ctx);
        SHA512_Update(&ctx, image, image_size);
        SHA512_Update(&ctx, vbmeta_digest, sizeof(vbmeta_digest));
        SHA512_Final(in.code_hash, &ctx);
        SHA512(key, key_size, in.authority_hash);
    } else {
        SHA512(image, image_size, in.code_hash);
    }
    in.config_type = kDiceConfigTypeDescriptor;
    in.config_descriptor = config;
    in.config_descriptor_size = config_size;
    in.mode = strcmp(argv[3], "normal") ? kDiceModeDebug : kDiceModeNormal;

    if (DiceAndroidHandoverMainFlow(NULL, handover, handover_size, &in, sizeof(next), next,
                                    &next_size) != kDiceResultOk) {
        fprintf(stderr, "DICE derivation failed\n");
        return 1;
    }

    FILE *f = fopen(argv[2], "wb");
    if (!f || fwrite(next, 1, next_size, f) != next_size || fclose(f)) {
        fprintf(stderr, "cannot write %s\n", argv[2]);
        return 1;
    }
    printf("DICE handover: %zu bytes, mode %s\n", next_size, argv[3]);
    return 0;
}
