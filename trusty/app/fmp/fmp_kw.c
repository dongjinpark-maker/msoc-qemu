/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Wrapped keys for FMP, the inline encryption of the UFS controller.
 *
 * Android's hardware-wrapped keys (Documentation/block/inline-encryption.rst in the kernel):
 * a class key exists in the clear only here. The kernel gets it
 *   - wrapped for storage (LT, long term), which vold keeps;
 *   - and wrapped for this boot (EPH, ephemeral), which it hands to FMP and back to us.
 *
 *   LT    version 4 | nonce 12 | class key 32 | tag 16      AES-256-GCM, storage key
 *   EPH   inline encryption key 64 | tag 16                 AES-256-GCM-SIV, pbk and iv
 *         software secret 32 | tag 16                       AES-256-GCM-SIV, secret key and iv,
 *                                                           bound to the 80 bytes before it
 * The layout of EPH is that of the Exynos driver. FMP opens the first part, and only that; the
 * second part is only for us. The driver has no place for a nonce, hence GCM-SIV.
 */
#include "fmp_kw.h"

#include <string.h>

#include "fmp_crypto.h"

#define LT_VERSION 1
#define LT_NONCE 4
#define LT_KEY 16
#define INLINE_KEY_BYTES 64
#define EPH_SECRET (INLINE_KEY_BYTES + FMP_TAG_BYTES)

_Static_assert(LT_KEY + FMP_KW_CLASS_KEY_BYTES + FMP_TAG_BYTES == FMP_KW_LT_BYTES, "LT");
_Static_assert(EPH_SECRET + FMP_KW_SW_SECRET_BYTES + FMP_TAG_BYTES == FMP_KW_EPH_BYTES, "EPH");

static void put_be32(uint8_t* p, uint32_t v) {
    p[0] = v >> 24;
    p[1] = v >> 16;
    p[2] = v >> 8;
    p[3] = v;
}

/*
 * NIST SP 800-108, counter mode with AES-256-CMAC: the derivation and the labels that Android
 * recommends and vts_kernel_encryption_test expects ("kdf1").
 */
static bool derive(const uint8_t class_key[FMP_KW_CLASS_KEY_BYTES],
                   const uint8_t* context,
                   size_t context_len,
                   uint8_t* out,
                   size_t out_len) {
    static const uint8_t label[11] = {0, 0, 0x40, 0, 0, 0, 0, 0, 0, 0, 0x20};
    uint8_t in[4 + sizeof(label) + 1 + 36 + 4];
    size_t len = 4;

    if (context_len > 36) {
        return false;
    }
    memcpy(in + len, label, sizeof(label));
    len += sizeof(label);
    in[len++] = 0;
    memcpy(in + len, context, context_len);
    len += context_len;
    put_be32(in + len, out_len * 8);
    len += 4;
    for (size_t i = 0; i < out_len / 16; i++) {
        put_be32(in, i + 1);
        if (!fmp_cmac(class_key, in, len, out + i * 16)) {
            return false;
        }
    }
    return true;
}

static bool derive_inline_key(const uint8_t* class_key, uint8_t key[INLINE_KEY_BYTES]) {
    static const uint8_t context[36] = "inline encryption key\0\0\0"
                                       "\x00\x00\x00\x02\x43\x00\x82\x50\x00\x00\x00";

    return derive(class_key, context, sizeof(context), key, INLINE_KEY_BYTES);
}

static bool derive_sw_secret(const uint8_t* class_key, uint8_t secret[FMP_KW_SW_SECRET_BYTES]) {
    static const uint8_t context[28] = "raw secret\0\0\0\0\0\0"
                                       "\x00\x00\x00\x02\x17\x00\x80\x50\x00\x00\x00";

    return derive(class_key, context, sizeof(context), secret, FMP_KW_SW_SECRET_BYTES);
}

static bool need_storage_key(struct fmp_kw* kw) {
    if (!kw->have_storage_key) {
        kw->have_storage_key = fmp_kw_get_storage_key(kw->storage_key);
    }
    return kw->have_storage_key;
}

static enum fmp_kw_status wrap_for_storage(struct fmp_kw* kw,
                                           const uint8_t class_key[FMP_KW_CLASS_KEY_BYTES],
                                           uint8_t lt[FMP_KW_LT_BYTES]) {
    const uint8_t version[LT_NONCE] = {LT_VERSION};

    if (!need_storage_key(kw) || !fmp_random(lt + LT_NONCE, LT_KEY - LT_NONCE)) {
        return FMP_KW_FAILED;
    }
    memcpy(lt, version, sizeof(version));
    return fmp_seal(FMP_AES_256_GCM, kw->storage_key, lt + LT_NONCE, version, sizeof(version),
                    class_key, FMP_KW_CLASS_KEY_BYTES, lt + LT_KEY)
                   ? FMP_KW_OK
                   : FMP_KW_FAILED;
}

static enum fmp_kw_status generate(struct fmp_kw* kw, const uint8_t* in, uint8_t* lt) {
    uint8_t class_key[FMP_KW_CLASS_KEY_BYTES];
    enum fmp_kw_status st = FMP_KW_FAILED;

    if (fmp_random(class_key, sizeof(class_key))) {
        st = wrap_for_storage(kw, class_key, lt);
    }
    fmp_wipe(class_key, sizeof(class_key));
    return st;
}

static enum fmp_kw_status prepare(struct fmp_kw* kw, const uint8_t* lt, uint8_t* eph) {
    const uint8_t version[LT_NONCE] = {LT_VERSION};
    uint8_t class_key[FMP_KW_CLASS_KEY_BYTES];
    uint8_t key[INLINE_KEY_BYTES], secret[FMP_KW_SW_SECRET_BYTES];
    enum fmp_kw_status st = FMP_KW_FAILED;

    if (!need_storage_key(kw) || kw->prepared >= FMP_KW_MAX_PREPARED) {
        return FMP_KW_FAILED;
    }
    if (memcmp(lt, version, sizeof(version)) ||
        !fmp_open(FMP_AES_256_GCM, kw->storage_key, lt + LT_NONCE, version, sizeof(version),
                  lt + LT_KEY, sizeof(class_key), class_key)) {
        st = FMP_KW_BAD_KEY;
    } else if (derive_inline_key(class_key, key) && derive_sw_secret(class_key, secret) &&
               fmp_seal(FMP_AES_256_GCM_SIV, kw->pbk, kw->iv, NULL, 0, key, sizeof(key), eph) &&
               fmp_seal(FMP_AES_256_GCM_SIV, kw->secret_key, kw->iv, eph, EPH_SECRET, secret,
                        sizeof(secret), eph + EPH_SECRET)) {
        kw->prepared++;
        st = FMP_KW_OK;
    }
    fmp_wipe(class_key, sizeof(class_key));
    fmp_wipe(key, sizeof(key));
    fmp_wipe(secret, sizeof(secret));
    return st;
}

static enum fmp_kw_status open_sw_secret(struct fmp_kw* kw, const uint8_t* eph, uint8_t* secret) {
    return fmp_open(FMP_AES_256_GCM_SIV, kw->secret_key, kw->iv, eph, EPH_SECRET,
                    eph + EPH_SECRET, FMP_KW_SW_SECRET_BYTES, secret)
                   ? FMP_KW_OK
                   : FMP_KW_BAD_KEY;
}

void fmp_kw_handle(struct fmp_kw* kw, struct fmp_kw_msg* msg) {
    static const struct {
        enum fmp_kw_status (*run)(struct fmp_kw*, const uint8_t*, uint8_t*);
        uint32_t in, out;
    } cmds[] = {
            [FMP_KW_GENERATE] = {generate, 0, FMP_KW_LT_BYTES},
            [FMP_KW_IMPORT] = {wrap_for_storage, FMP_KW_CLASS_KEY_BYTES, FMP_KW_LT_BYTES},
            [FMP_KW_PREPARE] = {prepare, FMP_KW_LT_BYTES, FMP_KW_EPH_BYTES},
            [FMP_KW_DERIVE_SW_SECRET] = {open_sw_secret, FMP_KW_EPH_BYTES,
                                         FMP_KW_SW_SECRET_BYTES},
    };
    uint32_t cmd = msg->cmd;
    uint8_t in[FMP_KW_EPH_BYTES];
    enum fmp_kw_status st = FMP_KW_BAD_REQUEST;

    memcpy(in, msg->data, sizeof(in));
    memset(msg->data, 0, sizeof(msg->data));
    if (msg->version == FMP_KW_MSG_VERSION && cmd < sizeof(cmds) / sizeof(cmds[0]) &&
        cmds[cmd].run && msg->len == cmds[cmd].in) {
        st = kw->ready ? cmds[cmd].run(kw, in, msg->data) : FMP_KW_NOT_READY;
    }
    if (st != FMP_KW_OK) {
        fmp_wipe(msg->data, sizeof(msg->data));
    }
    msg->version = FMP_KW_MSG_VERSION;
    msg->cmd = cmd | FMP_KW_RESPONSE;
    msg->status = st;
    msg->len = st == FMP_KW_OK ? cmds[cmd].out : 0;
    fmp_wipe(in, sizeof(in));
}
