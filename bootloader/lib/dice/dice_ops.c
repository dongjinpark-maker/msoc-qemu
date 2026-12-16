/*
 * The crypto operations open-dice asks its platform for (include/dice/ops.h), with the
 * algorithms of its BoringSSL Ed25519 configuration: SHA-512, HKDF-SHA-512, Ed25519
 * (src/boringssl_hash_kdf_ops.c and src/boringssl_ed25519_ops.c do the same with BoringSSL).
 * pvmfw derives its own key pair from the CDI it is handed in the same way
 * (packages/modules/Virtualization/docs/pvm_dice_chain.md, "Key derivation").
 */
#include <stdint.h>
#include <string.h>

#include "dice/config/cose_key_config.h"
#include "dice/dice.h"
#include "dice/ops.h"
#include "dice_sha512.h"
#include "ed25519.h"

#if DICE_PRIVATE_KEY_SEED_SIZE != 32 || DICE_PUBLIC_KEY_BUFFER_SIZE != 32 || \
    DICE_PRIVATE_KEY_BUFFER_SIZE != 64 || DICE_SIGNATURE_BUFFER_SIZE != 64
#error "open-dice must be configured for Ed25519 (include/dice/config/boringssl_ed25519)"
#endif

DiceResult DiceHash(void *context, const uint8_t *input, size_t input_size,
                    uint8_t output[DICE_HASH_SIZE]) {
    (void)context;
    dice_sha512(input, input_size, output);
    return kDiceResultOk;
}

DiceResult DiceKdf(void *context, size_t length, const uint8_t *ikm, size_t ikm_size,
                   const uint8_t *salt, size_t salt_size, const uint8_t *info, size_t info_size,
                   uint8_t *output) {
    (void)context;
    if (length > 255 * DICE_SHA512_SIZE) {
        return kDiceResultInvalidInput;
    }
    dice_hkdf_sha512(output, length, ikm, ikm_size, salt, salt_size, info, info_size);
    return kDiceResultOk;
}

DiceResult DiceGetKeyParam(void *context, DicePrincipal principal, DiceKeyParam *key_param) {
    (void)context;
    (void)principal;
    key_param->public_key_size = DICE_PUBLIC_KEY_BUFFER_SIZE;
    key_param->signature_size = DICE_SIGNATURE_BUFFER_SIZE;
    key_param->cose_key_type = kCoseKeyKtyOkp;
    key_param->cose_key_algorithm = kCoseAlgEdDsa;
    key_param->cose_key_curve = kCoseCrvEd25519;
    return kDiceResultOk;
}

DiceResult DiceKeypairFromSeed(void *context, DicePrincipal principal,
                               const uint8_t seed[DICE_PRIVATE_KEY_SEED_SIZE],
                               uint8_t public_key[DICE_PUBLIC_KEY_BUFFER_SIZE],
                               uint8_t private_key[DICE_PRIVATE_KEY_BUFFER_SIZE]) {
    (void)context;
    (void)principal;
    ed25519_keypair_from_seed(public_key, private_key, seed);
    return kDiceResultOk;
}

DiceResult DiceSign(void *context, const uint8_t *message, size_t message_size,
                    const uint8_t private_key[DICE_PRIVATE_KEY_BUFFER_SIZE],
                    uint8_t signature[DICE_SIGNATURE_BUFFER_SIZE]) {
    (void)context;
    ed25519_sign(signature, message, message_size, private_key);
    return kDiceResultOk;
}

/* Only the issuing side runs in the bootloader; nothing here checks a signature. */
DiceResult DiceVerify(void *context, const uint8_t *message, size_t message_size,
                      const uint8_t signature[DICE_SIGNATURE_BUFFER_SIZE],
                      const uint8_t public_key[DICE_PUBLIC_KEY_BUFFER_SIZE]) {
    (void)context;
    (void)message;
    (void)message_size;
    (void)signature;
    (void)public_key;
    return kDiceResultPlatformError;
}
