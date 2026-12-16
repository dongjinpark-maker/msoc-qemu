/*
 * SHA-512 for the DICE operations: libavb's implementation (libavb/crypto/sha512_impl.c),
 * which LK already builds for verified boot. Its context type is internal to libavb; this
 * module is built with AVB_COMPILATION to use it.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <libavb/avb_sha.h>

#define DICE_SHA512_SIZE 64

struct dice_sha512_ctx {
    AvbSHA512Ctx avb;
};

void dice_sha512_init(struct dice_sha512_ctx *ctx);
void dice_sha512_update(struct dice_sha512_ctx *ctx, const void *data, size_t len);
void dice_sha512_final(struct dice_sha512_ctx *ctx, uint8_t out[DICE_SHA512_SIZE]);
void dice_sha512(const void *data, size_t len, uint8_t out[DICE_SHA512_SIZE]);

/* HKDF (RFC 5869) with HMAC-SHA-512. An empty salt is a block of zeros, as in the RFC. */
void dice_hkdf_sha512(uint8_t *out, size_t out_len, const uint8_t *ikm, size_t ikm_len,
                      const uint8_t *salt, size_t salt_len, const uint8_t *info,
                      size_t info_len);
