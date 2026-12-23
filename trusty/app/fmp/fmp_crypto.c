/* SPDX-License-Identifier: BSD-2-Clause */
/* fmp_crypto.h on BoringSSL and Trusty's random numbers */
#include "fmp_crypto.h"

#include <lib/rng/trusty_rng.h>
#include <openssl/aead.h>
#include <openssl/cmac.h>
#include <openssl/err.h>
#include <openssl/mem.h>

static bool aead_begin(EVP_AEAD_CTX* ctx, enum fmp_aead alg, const uint8_t* key) {
    const EVP_AEAD* aead = alg == FMP_AES_256_GCM_SIV ? EVP_aead_aes_256_gcm_siv()
                                                      : EVP_aead_aes_256_gcm();

    EVP_AEAD_CTX_zero(ctx);
    return EVP_AEAD_CTX_init(ctx, aead, key, 32, FMP_TAG_BYTES, NULL);
}

/* the expanded key is in the context, and the cleanup function leaves it there */
static void aead_end(EVP_AEAD_CTX* ctx) {
    EVP_AEAD_CTX_cleanup(ctx);
    OPENSSL_cleanse(ctx, sizeof(*ctx));
    ERR_clear_error();
}

bool fmp_seal(enum fmp_aead alg,
              const uint8_t key[32],
              const uint8_t nonce[12],
              const uint8_t* aad,
              size_t aad_len,
              const uint8_t* in,
              size_t len,
              uint8_t* out) {
    EVP_AEAD_CTX ctx;
    size_t out_len = 0;
    bool ok = aead_begin(&ctx, alg, key) &&
              EVP_AEAD_CTX_seal(&ctx, out, &out_len, len + FMP_TAG_BYTES, nonce, 12, in, len, aad,
                                aad_len) &&
              out_len == len + FMP_TAG_BYTES;

    aead_end(&ctx);
    return ok;
}

bool fmp_open(enum fmp_aead alg,
              const uint8_t key[32],
              const uint8_t nonce[12],
              const uint8_t* aad,
              size_t aad_len,
              const uint8_t* in,
              size_t len,
              uint8_t* out) {
    EVP_AEAD_CTX ctx;
    size_t out_len = 0;
    bool ok = aead_begin(&ctx, alg, key) &&
              EVP_AEAD_CTX_open(&ctx, out, &out_len, len, nonce, 12, in, len + FMP_TAG_BYTES, aad,
                                aad_len) &&
              out_len == len;

    aead_end(&ctx);
    return ok;
}

bool fmp_cmac(const uint8_t key[32], const uint8_t* in, size_t len, uint8_t mac[16]) {
    return AES_CMAC(mac, key, 32, in, len);
}

bool fmp_random(uint8_t* out, size_t len) {
    return trusty_rng_secure_rand(out, len) == 0;
}

void fmp_wipe(void* p, size_t len) {
    OPENSSL_cleanse(p, len);
}
