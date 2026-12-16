/*
 * Ed25519 (RFC 8032) as open-dice's Ed25519 operations need it. The private key is the
 * 32-byte seed followed by the public key, as in BoringSSL.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

void ed25519_keypair_from_seed(uint8_t public_key[32], uint8_t private_key[64],
                               const uint8_t seed[32]);
void ed25519_sign(uint8_t signature[64], const uint8_t *message, size_t message_len,
                  const uint8_t private_key[64]);
