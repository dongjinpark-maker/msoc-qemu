/* SPDX-License-Identifier: BSD-2-Clause */
/* What fmp_kw.c needs from a crypto library. All of it returns false on failure. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FMP_TAG_BYTES 16

enum fmp_aead {
    FMP_AES_256_GCM,     /* a nonce must not be used twice with a key */
    FMP_AES_256_GCM_SIV, /* RFC 8452: it may */
};

/* @out has room for @len + FMP_TAG_BYTES */
bool fmp_seal(enum fmp_aead alg,
              const uint8_t key[32],
              const uint8_t nonce[12],
              const uint8_t* aad,
              size_t aad_len,
              const uint8_t* in,
              size_t len,
              uint8_t* out);
/* @in is @len bytes and the tag; false also if it is not genuine */
bool fmp_open(enum fmp_aead alg,
              const uint8_t key[32],
              const uint8_t nonce[12],
              const uint8_t* aad,
              size_t aad_len,
              const uint8_t* in,
              size_t len,
              uint8_t* out);
bool fmp_cmac(const uint8_t key[32], const uint8_t* in, size_t len, uint8_t mac[16]);
bool fmp_random(uint8_t* out, size_t len);
void fmp_wipe(void* p, size_t len);
