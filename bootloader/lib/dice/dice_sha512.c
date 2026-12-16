/*
 * SHA-512, HMAC-SHA-512 (RFC 2104) and HKDF-SHA-512 (RFC 5869) for the DICE operations.
 * open-dice derives every key seed and CDI with HKDF-SHA-512 (boringssl_hash_kdf_ops.c);
 * pvmfw does the same, so the two must agree bit for bit (AVF docs/pvm_dice_chain.md).
 */
#include "dice_sha512.h"

#include <lib/dice_lk.h>
#include <string.h>

#define SHA512_BLOCK 128

void dice_sha512_init(struct dice_sha512_ctx *ctx) {
    avb_sha512_init(&ctx->avb);
}

void dice_sha512_update(struct dice_sha512_ctx *ctx, const void *data, size_t len) {
    avb_sha512_update(&ctx->avb, data, len);
}

void dice_sha512_final(struct dice_sha512_ctx *ctx, uint8_t out[DICE_SHA512_SIZE]) {
    memcpy(out, avb_sha512_final(&ctx->avb), DICE_SHA512_SIZE);
    memset(ctx, 0, sizeof(*ctx));
}

void dice_sha512(const void *data, size_t len, uint8_t out[DICE_SHA512_SIZE]) {
    struct dice_sha512_ctx ctx;

    dice_sha512_init(&ctx);
    dice_sha512_update(&ctx, data, len);
    dice_sha512_final(&ctx, out);
}

struct hmac_ctx {
    struct dice_sha512_ctx inner;
    struct dice_sha512_ctx outer;
};

static void hmac_init(struct hmac_ctx *h, const uint8_t *key, size_t key_len) {
    uint8_t block[SHA512_BLOCK], pad[SHA512_BLOCK];

    memset(block, 0, sizeof(block));
    if (key_len > SHA512_BLOCK) {
        dice_sha512(key, key_len, block);
    } else if (key_len) {
        memcpy(block, key, key_len);
    }

    for (size_t i = 0; i < SHA512_BLOCK; i++) {
        pad[i] = block[i] ^ 0x36;
    }
    dice_sha512_init(&h->inner);
    dice_sha512_update(&h->inner, pad, sizeof(pad));

    for (size_t i = 0; i < SHA512_BLOCK; i++) {
        pad[i] = block[i] ^ 0x5c;
    }
    dice_sha512_init(&h->outer);
    dice_sha512_update(&h->outer, pad, sizeof(pad));

    memset(block, 0, sizeof(block));
    memset(pad, 0, sizeof(pad));
}

static void hmac_final(struct hmac_ctx *h, uint8_t out[DICE_SHA512_SIZE]) {
    uint8_t inner[DICE_SHA512_SIZE];

    dice_sha512_final(&h->inner, inner);
    dice_sha512_update(&h->outer, inner, sizeof(inner));
    dice_sha512_final(&h->outer, out);
    memset(inner, 0, sizeof(inner));
}

void dice_hkdf_sha512(uint8_t *out, size_t out_len, const uint8_t *ikm, size_t ikm_len,
                      const uint8_t *salt, size_t salt_len, const uint8_t *info,
                      size_t info_len) {
    uint8_t prk[DICE_SHA512_SIZE], t[DICE_SHA512_SIZE];
    struct hmac_ctx h;
    size_t done = 0;
    uint8_t counter = 1;

    /* extract */
    hmac_init(&h, salt, salt_len);
    dice_sha512_update(&h.inner, ikm, ikm_len);
    hmac_final(&h, prk);

    /* expand: T(i) = HMAC(PRK, T(i-1) | info | i), at most 255 blocks */
    while (done < out_len && counter != 0) {
        const size_t n = (out_len - done < sizeof(t)) ? out_len - done : sizeof(t);

        hmac_init(&h, prk, sizeof(prk));
        if (counter > 1) {
            dice_sha512_update(&h.inner, t, sizeof(t));
        }
        dice_sha512_update(&h.inner, info, info_len);
        dice_sha512_update(&h.inner, &counter, 1);
        hmac_final(&h, t);

        memcpy(out + done, t, n);
        done += n;
        counter++;
    }

    memset(prk, 0, sizeof(prk));
    memset(t, 0, sizeof(t));
}

void dice_sha512_bufs(const struct dice_buf *bufs, size_t count,
                      uint8_t out[DICE_LK_SHA512_SIZE]) {
    struct dice_sha512_ctx ctx;

    dice_sha512_init(&ctx);
    for (size_t i = 0; i < count; i++) {
        dice_sha512_update(&ctx, bufs[i].data, bufs[i].len);
    }
    dice_sha512_final(&ctx, out);
}
