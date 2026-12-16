/*
 * Ed25519 (RFC 8032): key pair from a 32-byte seed, and signing.
 *
 * The field and group arithmetic is BoringSSL's curve25519 code as the ring crate carries it
 * (crypto/curve25519/curve25519.c in external/rust/android-crates-io/crates/ring): plain C,
 * no assembly, written to be built for freestanding targets. The steps below are those of
 * BoringSSL's ED25519_keypair_from_seed() and ED25519_sign(), which open-dice's Ed25519
 * operations (src/boringssl_ed25519_ops.c) call. SHA-512 is libavb's.
 */
#include "ed25519.h"

#include <string.h>

#include "dice_sha512.h"

/* ring's internal header: the types fe and ge_p3 and its symbol prefix */
#include "crypto/curve25519/internal.h"

/* exported by curve25519.c, declared only on the Rust side of ring */
void x25519_ge_scalarmult_base(ge_p3 *h, const uint8_t a[32], int use_adx);
void x25519_sc_reduce(uint8_t s[64]);
void x25519_sc_muladd(uint8_t *s, const uint8_t *a, const uint8_t *b, const uint8_t *c);
void x25519_fe_invert(fe *out, const fe *z);
void x25519_fe_mul_ttt(fe *h, const fe *f, const fe *g);
void x25519_fe_tobytes(uint8_t s[32], const fe *h);
uint8_t x25519_fe_isnegative(const fe *f);

/* Encoding of a point (RFC 8032 5.1.2): y, with the sign of x in the top bit. */
static void ge_p3_encode(uint8_t out[32], const ge_p3 *h) {
    fe recip, x, y;

    x25519_fe_invert(&recip, &h->Z);
    x25519_fe_mul_ttt(&x, &h->X, &recip);
    x25519_fe_mul_ttt(&y, &h->Y, &recip);
    x25519_fe_tobytes(out, &y);
    out[31] ^= (uint8_t)(x25519_fe_isnegative(&x) << 7);
}

/* the secret scalar and the prefix: SHA-512 of the seed, the scalar clamped */
static void expand_seed(uint8_t az[64], const uint8_t seed[32]) {
    dice_sha512(seed, 32, az);
    az[0] &= 248;
    az[31] &= 63;
    az[31] |= 64;
}

void ed25519_keypair_from_seed(uint8_t public_key[32], uint8_t private_key[64],
                               const uint8_t seed[32]) {
    uint8_t az[64];
    ge_p3 a;

    expand_seed(az, seed);
    x25519_ge_scalarmult_base(&a, az, 0);
    ge_p3_encode(public_key, &a);

    memcpy(private_key, seed, 32);
    memcpy(private_key + 32, public_key, 32);
    memset(az, 0, sizeof(az));
}

void ed25519_sign(uint8_t signature[64], const uint8_t *message, size_t message_len,
                  const uint8_t private_key[64]) {
    struct dice_sha512_ctx ctx;
    uint8_t az[64], nonce[64], hram[64];
    ge_p3 r;

    expand_seed(az, private_key);

    /* r = SHA-512(prefix || M) mod L, R = rB */
    dice_sha512_init(&ctx);
    dice_sha512_update(&ctx, az + 32, 32);
    dice_sha512_update(&ctx, message, message_len);
    dice_sha512_final(&ctx, nonce);
    x25519_sc_reduce(nonce);
    x25519_ge_scalarmult_base(&r, nonce, 0);
    ge_p3_encode(signature, &r);

    /* k = SHA-512(R || A || M) mod L, S = r + k * s mod L */
    dice_sha512_init(&ctx);
    dice_sha512_update(&ctx, signature, 32);
    dice_sha512_update(&ctx, private_key + 32, 32);
    dice_sha512_update(&ctx, message, message_len);
    dice_sha512_final(&ctx, hram);
    x25519_sc_reduce(hram);
    x25519_sc_muladd(signature + 32, hram, az, nonce);

    memset(az, 0, sizeof(az));
    memset(nonce, 0, sizeof(nonce));
}
