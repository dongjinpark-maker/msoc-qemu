/*
 * Host check of lib/dice's Ed25519 and HKDF-SHA-512 against BoringSSL (the implementation
 * open-dice and pvmfw use). Random seeds, messages, keys and lengths; any difference fails.
 * Built and run by scripts/lk_dice_check.sh.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <openssl/curve25519.h>
#include <openssl/digest.h>
#include <openssl/hkdf.h>
#include <openssl/rand.h>

#include "dice_sha512.h"
#include "ed25519.h"

static unsigned rnd(unsigned n) {
    unsigned v;

    RAND_bytes((uint8_t *)&v, sizeof(v));
    return n ? v % n : 0;
}

int main(void) {
    static uint8_t msg[4096], ikm[300], salt[300], info[300];
    int fails = 0;

    for (int i = 0; i < 2000; i++) {
        uint8_t seed[32], pub_a[32], pub_b[32], priv_a[64], priv_b[64], sig_a[64], sig_b[64];
        const size_t len = rnd(sizeof(msg) + 1);

        RAND_bytes(seed, sizeof(seed));
        RAND_bytes(msg, len);
        ED25519_keypair_from_seed(pub_a, priv_a, seed);
        ed25519_keypair_from_seed(pub_b, priv_b, seed);
        ED25519_sign(sig_a, msg, len, priv_a);
        ed25519_sign(sig_b, msg, len, priv_b);
        if (memcmp(pub_a, pub_b, 32) || memcmp(priv_a, priv_b, 64) || memcmp(sig_a, sig_b, 64)) {
            printf("ed25519 differs (case %d, message %zu bytes)\n", i, len);
            fails++;
        }
        if (!ED25519_verify(msg, len, sig_b, pub_b)) {
            printf("ed25519 signature does not verify (case %d)\n", i);
            fails++;
        }
    }

    for (int i = 0; i < 2000; i++) {
        uint8_t out_a[600], out_b[600];
        const size_t ikm_len = rnd(sizeof(ikm) + 1), salt_len = rnd(sizeof(salt) + 1);
        const size_t info_len = rnd(sizeof(info) + 1), out_len = 1 + rnd(sizeof(out_a));

        RAND_bytes(ikm, ikm_len);
        RAND_bytes(salt, salt_len);
        RAND_bytes(info, info_len);
        if (!HKDF(out_a, out_len, EVP_sha512(), ikm, ikm_len, salt, salt_len, info, info_len)) {
            printf("BoringSSL HKDF failed\n");
            return 1;
        }
        dice_hkdf_sha512(out_b, out_len, ikm, ikm_len, salt, salt_len, info, info_len);
        if (memcmp(out_a, out_b, out_len)) {
            printf("hkdf differs (case %d: ikm %zu salt %zu info %zu out %zu)\n", i, ikm_len,
                   salt_len, info_len, out_len);
            fails++;
        }
    }

    printf("ed25519 2000 cases, hkdf-sha512 2000 cases: %s\n", fails ? "FAIL" : "same as BoringSSL");
    return fails ? 1 : 0;
}
