/*
 * Signature primitive of the msoc boot chain. One algorithm is built into the boot stages
 * (MSOC_SIGN_ALG in platform.mk):
 *   ecdsa-p384  msoc_mbedtls_crypto.c  ECDSA P-384 over SHA-384, Mbed TLS
 *   rsa4096     msoc_avb_crypto.c      RSASSA-PKCS1-v1_5 RSA-4096 over SHA-512, libavb
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef MSOC_CRYPTO_H
#define MSOC_CRYPTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * True if @sig (the signature bytes of a sign field) is a good signature by the root key
 * @key over @data. The key format belongs to the backend (scripts/msoc_image.py pubkey
 * writes it).
 */
bool msoc_crypto_verify(const uint8_t *key, size_t key_len,
			const uint8_t *sig, size_t sig_len,
			const void *data, size_t len);

/* SHA-384 of one buffer (msoc_sha384.c), the hash of the ecdsa-p384 backend */
#define MSOC_SHA384_LEN		48U
void msoc_sha384(const void *data, size_t len, uint8_t out[MSOC_SHA384_LEN]);

#endif /* MSOC_CRYPTO_H */
