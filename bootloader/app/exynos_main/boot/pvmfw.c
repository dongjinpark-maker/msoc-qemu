/*
 * pvmfw: the firmware of AVF protected VMs, loaded by the bootloader and handed to pKVM
 * (packages/modules/Virtualization/docs/abl.md, guest/pvmfw/README.md "pvmfw Loading" and
 * "Configuration Data").
 *
 *   1. load_boot_images() reads the pvmfw partition of the slot (a boot image v3: one header
 *      page, then pvmfw.bin as the "kernel") to PVMFW_IMAGE_BASE.
 *   2. avb_main() verifies it with the other images: vbmeta holds its hash descriptor.
 *   3. pvmfw_prepare() puts pvmfw.bin at PVMFW_BASE and its configuration data at the next
 *      4 KiB boundary: header version 1.2, the DICE handover and the VM reference DT. pvmfw
 *      lets a VM's device tree carry the reference DT's properties only with the same values:
 *        /avf/secretkeeper_public_key  when the TEE gave Secretkeeper's key. AVF puts the key
 *            it gets from the Secretkeeper HAL there, and a protected VM trusts it as the
 *            identity of the Secretkeeper it talks to (system/secretkeeper README).
 *        /firmware/android             the root of trust this bootloader gave Android
 *            (androidboot.vbmeta.device_state, .digest, .public_key_digest,
 *            androidboot.verifiedbootstate). AVF passes Android's ro.boot.* values of these to
 *            the security VM as host.* properties; pvmfw lets them through only when they are
 *            the bootloader's (packages/modules/Virtualization, virtmgr "forward_rot").
 *   4. pvmfw_fixup_fdt() describes the region to the kernel: a reserved-memory node with
 *      compatible "linux,pkvm-guest-firmware-memory" and no-map. The reference DT's properties
 *      also go under /avf/reference of the kernel's device tree, as the pvmfw README asks
 *      (AVF reads them there when the Secretkeeper HAL is older than version 2). pKVM takes the region over
 *      while it initialises, keeps it from the host, and copies it into each protected VM it
 *      creates. It clears the region on system reset and off, so it is loaded on every boot.
 *
 * Only when the kernel is entered at EL2 (pKVM). Failures leave the device without pvmfw:
 * Android then runs no protected VM, everything else boots as before.
 *
 * DICE: pvmfw needs a DICE handover (CDIs and the chain so far) and adds its own layer. The
 * certificate made here describes what pvmfw runs on:
 *   code       SHA-512 over pvmfw.bin and the vbmeta digest of the slot. The vbmeta structs
 *              hold the hashes of the boot (kernel, so pKVM itself) and vendor_boot (pKVM's
 *              modules) images and of pvmfw; AVF asks for pvmfw and the hypervisor to be in
 *              the last vendor certificate (docs/pvm_dice_chain.md).
 *   authority  SHA-512 of the AVB public key that verifies those images (avb_root_pubkey.h)
 *   config     component "msoc_pvmfw_loader", version 1, security version 1, RKP VM marker
 *              (AVF wants the marker in the vendor certificates up to pvmfw)
 *   mode       normal only when the device is locked and everything verified, else debug
 *   hidden     zero (no factory reset secret yet)
 * The handover it starts from is the TEE's (tee_session.c): Trusty's hwbcc holds the UDS and
 * hands this stage its CDIs and the chain so far ("ABL"). Without a TEE (other firmware
 * configurations) it is a fixed public test UDS, the same one as the development path
 * (android/pvmfw/dice_handover.c). With a TEE that gave nothing, pvmfw is not handed over.
 */
#include <boot.h>

#include <arch/ops.h>
#include <lib/dice_lk.h>
#include <libfdt.h>
#include <platform.h>
#include <stdio.h>
#include <string.h>
#include <target/board.h>
#include <target/boot_layout.h>

#include "avb_root_pubkey.h"
#include "dice/android.h"
#include "dice/cbor_writer.h"
#include "dice/dice.h"

#define PVMFW_CONFIG_MAGIC      0x666d7670u     /* "pvmf" */
#define PVMFW_CONFIG_VERSION    ((1u << 16) | 2u)
#define PVMFW_CONFIG_ENTRIES    4               /* 1.2: DICE, debug policy, VM DTBO, VM reference DT */
#define PVMFW_HANDOVER_MAX      4096
#define PVMFW_REF_DT_MAX        1024
#define PAGE_4K                 4096UL

struct pvmfw_config_header {
    uint32_t magic;
    uint32_t version;
    uint32_t total_size;
    uint32_t flags;
    struct {
        uint32_t offset;
        uint32_t size;
    } entry[PVMFW_CONFIG_ENTRIES];
};

static bool image_loaded;
static const uint8_t *tee_handover;
static size_t tee_handover_size;
static bool tee_expected;
static uint8_t sk_key[256];
static size_t sk_key_size;

/* /firmware/android of the reference DT: property, and the androidboot word its value comes from */
static const struct {
    const char *prop;
    const char *word;
} rot_words[] = {
    {"host.vbmeta.device_state", "androidboot.vbmeta.device_state="},
    {"host.vbmeta.digest", "androidboot.vbmeta.digest="},
    {"host.vbmeta.public_key_digest", "androidboot.vbmeta.public_key_digest="},
    {"host.verifiedbootstate", "androidboot.verifiedbootstate="},
};
static char rot_values[countof(rot_words)][132];
static bool measured;
static bool verified;
static uint8_t vbmeta_digest[32];
static bool ready;

void pvmfw_image_loaded(void) {
    image_loaded = true;
}

bool pvmfw_is_loaded(void) {
    return image_loaded;
}

void pvmfw_set_dice_handover(const uint8_t *handover, size_t size) {
    tee_expected = true;
    tee_handover = size ? handover : NULL;
    tee_handover_size = size;
}

void pvmfw_set_secretkeeper_key(const uint8_t *key, size_t size) {
    sk_key_size = (size <= sizeof(sk_key)) ? size : 0;
    if (sk_key_size) {
        memcpy(sk_key, key, sk_key_size);
    }
}

/* the value of each androidboot word above, as the bootloader gives it to Android */
void pvmfw_set_root_of_trust(const char *avb_cmdline, const char *verifiedbootstate) {
    for (size_t i = 0; i < countof(rot_words); i++) {
        const size_t wlen = strlen(rot_words[i].word);
        const char *text[] = {avb_cmdline, verifiedbootstate};

        rot_values[i][0] = '\0';
        for (size_t t = 0; t < countof(text); t++) {
            const char *v = text[t] ? strstr(text[t], rot_words[i].word) : NULL;

            if (v && (v == text[t] || v[-1] == ' ')) {
                v += wlen;
                const char *end = strchr(v, ' ');
                const size_t n = end ? (size_t)(end - v) : strlen(v);
                if (n < sizeof(rot_values[i])) {
                    memcpy(rot_values[i], v, n);
                    rot_values[i][n] = '\0';
                }
                break;
            }
        }
    }
}

void pvmfw_set_verification(bool ok, const uint8_t digest[32]) {
    verified = ok;
    if (digest) {
        memcpy(vbmeta_digest, digest, sizeof(vbmeta_digest));
        measured = true;
    }
}

/*
 * The handover of a stage that holds the UDS: both CDIs are the UDS and there is no chain.
 * open-dice then starts the chain with the public key derived from the UDS.
 */
static size_t test_uds_handover(uint8_t *buf, size_t len) {
    static const char label[] = "msoc test UDS for the pvmfw development path, public";
    const struct dice_buf in = {label, sizeof(label) - 1};
    uint8_t digest[DICE_LK_SHA512_SIZE];
    struct CborOut out;

    dice_sha512_bufs(&in, 1, digest);
    CborOutInit(buf, len, &out);
    CborWriteMap(2, &out);
    CborWriteInt(1, &out);
    CborWriteBstr(DICE_CDI_SIZE, digest, &out);
    CborWriteInt(2, &out);
    CborWriteBstr(DICE_CDI_SIZE, digest, &out);
    memset(digest, 0, sizeof(digest));
    return CborOutOverflowed(&out) ? 0 : CborOutSize(&out);
}

static int make_handover(const uint8_t *bin, size_t bin_size, bool locked, uint8_t *out,
                         size_t out_len, size_t *out_size) {
    static uint8_t current[PVMFW_HANDOVER_MAX];
    uint8_t config[256];
    size_t current_size, config_size;
    DiceInputValues in;
    DiceResult r;

    const DiceAndroidConfigValues cfg = {
        .configs = DICE_ANDROID_CONFIG_COMPONENT_NAME | DICE_ANDROID_CONFIG_COMPONENT_VERSION |
                   DICE_ANDROID_CONFIG_SECURITY_VERSION | DICE_ANDROID_CONFIG_RKP_VM_MARKER,
        .component_name = "msoc_pvmfw_loader",
        .component_version = 1,
        .security_version = 1,
    };
    if (DiceAndroidFormatConfigDescriptor(&cfg, sizeof(config), config, &config_size) !=
        kDiceResultOk) {
        return -1;
    }

    if (tee_expected) {
        if (!tee_handover || tee_handover_size > sizeof(current)) {
            printf("pvmfw: no DICE handover from the TEE\n");
            return -1;
        }
        memcpy(current, tee_handover, tee_handover_size);
        current_size = tee_handover_size;
    } else {
        current_size = test_uds_handover(current, sizeof(current));
        if (!current_size) {
            return -1;
        }
    }

    memset(&in, 0, sizeof(in));
    const struct dice_buf code[] = {{bin, bin_size}, {vbmeta_digest, sizeof(vbmeta_digest)}};
    dice_sha512_bufs(code, countof(code), in.code_hash);
    const struct dice_buf authority = {avb_root_pubkey, sizeof(avb_root_pubkey)};
    dice_sha512_bufs(&authority, 1, in.authority_hash);
    in.config_type = kDiceConfigTypeDescriptor;
    in.config_descriptor = config;
    in.config_descriptor_size = config_size;
    in.mode = (locked && verified) ? kDiceModeNormal : kDiceModeDebug;

    r = DiceAndroidHandoverMainFlow(NULL, current, current_size, &in, out_len, out, out_size);
    memset(current, 0, sizeof(current));
    if (r != kDiceResultOk) {
        printf("pvmfw: DICE derivation failed (%d)\n", (int)r);
        return -1;
    }
    printf("pvmfw: DICE mode %s, from %s\n", in.mode == kDiceModeNormal ? "normal" : "debug",
           tee_expected ? "the TEE (hwbcc)" : "the test UDS");
    return 0;
}

/*
 * The chain part of the handover: a map of three, the CDIs first (1: bstr .size 32,
 * 2: bstr .size 32), then 3: the chain. Its hash goes to the log so that the host can check
 * the derivation (scripts/pvmfw_dice_check.sh); the CDIs stay out of it.
 */
static void log_chain(const uint8_t *handover, size_t size) {
    const size_t chain_offset = 1 + (1 + 2 + DICE_CDI_SIZE) * 2 + 1;
    uint8_t digest[DICE_LK_SHA512_SIZE];

    if (size <= chain_offset || handover[0] != 0xa3) {
        return;
    }
    const struct dice_buf chain = {handover + chain_offset, size - chain_offset};
    dice_sha512_bufs(&chain, 1, digest);
    printf("pvmfw: DICE chain %zu bytes, sha512 ", chain.len);
    for (int i = 0; i < 8; i++) {
        printf("%02x", digest[i]);
    }
    printf("\n");
}

/* The VM reference DT (see the top of this file). Returns its size, 0 when it cannot be made. */
static size_t make_reference_dt(uint8_t *buf, size_t len) {
    int node, fw, ret;

    ret = fdt_create_empty_tree(buf, len);
    if (!ret && sk_key_size) {
        node = fdt_add_subnode(buf, 0, "avf");
        ret = (node < 0) ? node : fdt_setprop(buf, node, "secretkeeper_public_key", sk_key, sk_key_size);
    }
    if (!ret) {
        fw = fdt_add_subnode(buf, 0, "firmware");
        node = (fw < 0) ? fw : fdt_add_subnode(buf, fw, "android");
        ret = (node < 0) ? node : fdt_setprop_string(buf, node, "compatible", "android,firmware");
        for (size_t i = 0; !ret && i < countof(rot_words); i++) {
            if (rot_values[i][0]) {
                ret = fdt_setprop_string(buf, node, rot_words[i].prop, rot_values[i]);
            }
        }
    }
    if (!ret) {
        ret = fdt_pack(buf);
    }
    if (ret) {
        printf("pvmfw: cannot make the VM reference DT: %s\n", fdt_strerror(ret));
        return 0;
    }
    return fdt_totalsize(buf);
}

int pvmfw_prepare(bool locked) {
    const struct boot_img_hdr_v4 *hdr = boot_phys_to_virt(PVMFW_IMAGE_BASE);
    uint8_t *region = boot_phys_to_virt(PVMFW_BASE);
    struct pvmfw_config_header *config;
    uint8_t *blob;
    size_t handover_size, ref_dt_size, config_offset, blob_offset, ref_dt_offset;

    ready = false;
    if (!image_loaded) {
        return -1;
    }
    if (!measured) {
        printf("pvmfw: not verified by AVB, not handed over\n");
        return -1;
    }
    if (hdr->kernel_size == 0 || PAGE_4K + hdr->kernel_size > PVMFW_IMAGE_MAX_SIZE) {
        printf("pvmfw: no binary in the image\n");
        return -1;
    }

    const size_t bin_size = hdr->kernel_size;
    config_offset = ALIGN(bin_size, PAGE_4K);
    blob_offset = ALIGN(sizeof(*config), 8);
    if (config_offset + blob_offset + PVMFW_HANDOVER_MAX + PVMFW_REF_DT_MAX > PVMFW_SIZE) {
        printf("pvmfw: binary of 0x%zx bytes leaves no room for its configuration\n", bin_size);
        return -1;
    }

    memset(region, 0, PVMFW_SIZE);
    memcpy(region, (const uint8_t *)hdr + PAGE_4K, bin_size);

    config = (struct pvmfw_config_header *)(region + config_offset);
    blob = (uint8_t *)config + blob_offset;
    if (make_handover(region, bin_size, locked, blob, PVMFW_HANDOVER_MAX, &handover_size)) {
        memset(region, 0, PVMFW_SIZE);
        return -1;
    }
    log_chain(blob, handover_size);

    ref_dt_offset = blob_offset + ALIGN(handover_size, 8);
    ref_dt_size = make_reference_dt((uint8_t *)config + ref_dt_offset, PVMFW_REF_DT_MAX);

    config->magic = PVMFW_CONFIG_MAGIC;
    config->version = PVMFW_CONFIG_VERSION;
    config->total_size = ref_dt_offset + ALIGN(ref_dt_size, 8);
    config->flags = 0;
    config->entry[0].offset = blob_offset;
    config->entry[0].size = handover_size;
    /* entries 1 and 2 (debug policy, VM DTBO) stay empty: size 0 */
    if (ref_dt_size) {
        config->entry[3].offset = ref_dt_offset;
        config->entry[3].size = ref_dt_size;
        printf("pvmfw: VM reference DT (%zu bytes): root of trust (%s, %s)%s\n", ref_dt_size,
               rot_values[0], rot_values[3], sk_key_size ? ", Secretkeeper's key" : "");
    }

    arch_clean_cache_range((addr_t)region, PVMFW_SIZE);
    printf("pvmfw: %zu bytes and configuration v1.2 (%u bytes) at 0x%lx, region 0x%lx bytes\n",
           bin_size, config->total_size, PVMFW_BASE, PVMFW_SIZE);
    ready = true;
    return 0;
}

/* /reserved-memory with the root's cells (both machines: two address and two size cells) */
static int reserved_memory_node(void *fdt) {
    int node = fdt_path_offset(fdt, "/reserved-memory");
    int ret;

    if (node >= 0) {
        return node;
    }
    node = fdt_add_subnode(fdt, 0, "reserved-memory");
    if (node < 0) {
        return node;
    }
    ret = fdt_setprop_u32(fdt, node, "#address-cells", 2);
    if (!ret) {
        ret = fdt_setprop_u32(fdt, node, "#size-cells", 2);
    }
    if (!ret) {
        ret = fdt_setprop_empty(fdt, node, "ranges");
    }
    return ret ? ret : node;
}

int pvmfw_fixup_fdt(void *fdt) {
    char name[48];
    fdt32_t reg[4];
    int parent, node, ret;

    if (!ready) {
        return 0;
    }
    parent = reserved_memory_node(fdt);
    if (parent < 0) {
        return parent;
    }
    snprintf(name, sizeof(name), "pkvm-guest-firmware@%lx", PVMFW_BASE);
    node = fdt_add_subnode(fdt, parent, name);
    if (node < 0) {
        return node;
    }
    reg[0] = cpu_to_fdt32((uint64_t)PVMFW_BASE >> 32);
    reg[1] = cpu_to_fdt32((uint32_t)PVMFW_BASE);
    reg[2] = cpu_to_fdt32((uint64_t)PVMFW_SIZE >> 32);
    reg[3] = cpu_to_fdt32((uint32_t)PVMFW_SIZE);
    ret = fdt_setprop_string(fdt, node, "compatible", "linux,pkvm-guest-firmware-memory");
    if (!ret) {
        ret = fdt_setprop(fdt, node, "reg", reg, sizeof(reg));
    }
    if (!ret) {
        ret = fdt_setprop_empty(fdt, node, "no-map");
    }
    if (!ret) {
        printf("fdt: added /reserved-memory/%s for pKVM\n", name);
    }

    /* the reference DT's properties, under /avf/reference of the host's device tree */
    if (!ret && sk_key_size) {
        int avf = fdt_path_offset(fdt, "/avf");

        if (avf < 0) {
            avf = fdt_add_subnode(fdt, 0, "avf");
        }
        node = (avf < 0) ? avf : fdt_add_subnode(fdt, avf, "reference");
        node = (node < 0) ? node : fdt_add_subnode(fdt, node, "avf");
        ret = (node < 0) ? node
                         : fdt_setprop(fdt, node, "secretkeeper_public_key", sk_key, sk_key_size);
    }
    return ret;
}
