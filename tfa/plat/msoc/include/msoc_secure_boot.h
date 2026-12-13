/*
 * Image signature of the msoc boot chain.
 *
 * Every image of the boot storage ends in a sign field. The layout is the one the public
 * Exynos850 bootloader declares as SB_V40_SIGN_FIELD (platform/secure_boot.h): four 32-bit
 * words and 512 bytes of signature. The four words are the parameters the Exynos signing
 * tool (cslv, "CodeSigner Lite Version") takes: rollback count, sign type, key type, key
 * index.
 *
 *   slot:  [ image | zero padding | rp_count sign_type key_type key_index | signature ]
 *          '---------------------------- signed --------------------------'
 *
 * The boot chain is built for one sign type (MSOC_SIGN_ALG): ECDSA P-384 by default.
 * The numeric values of sign_type and key_type below are this project's. The values the
 * Exynos tools use are not public.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef MSOC_SECURE_BOOT_H
#define MSOC_SECURE_BOOT_H

#include <stddef.h>
#include <stdint.h>

#define MSOC_SB_SIGN_LEN		512

struct msoc_sign_field {
	uint32_t rp_count;	/* rollback protection count of the image */
	uint32_t sign_type;	/* MSOC_SIGN_TYPE_* */
	uint32_t key_type;	/* MSOC_KEY_TYPE_* */
	uint32_t key_index;	/* which key of that type */
	uint8_t sign[MSOC_SB_SIGN_LEN];
};

/* RSASSA-PKCS1-v1_5, RSA-4096, SHA-512. The signature fills the 512 bytes. */
#define MSOC_SIGN_TYPE_RSA4096_SHA512	1U
/* ECDSA P-521, SHA-512: r and s in 68 bytes each (as in SB_ECDSA_SIGN). Not implemented. */
#define MSOC_SIGN_TYPE_ECDSA521_SHA512	2U
/* ECDSA P-384, SHA-384: r and s, 48 bytes each, big endian; the rest of the field is zero. */
#define MSOC_SIGN_TYPE_ECDSA384_SHA384	3U

/* root keys held by the boot ROM (on a SoC: their hash is in OTP) */
#define MSOC_KEY_TYPE_ROOT		0U

/*
 * Verify the slot at @base of @size bytes. @name is for the log.
 * Returns 0 if the signature is good and the image is not older than allowed.
 */
int msoc_sb_verify_slot(const char *name, uintptr_t base, size_t size);

/*
 * Lowest rollback count accepted for an image. A SoC reads this from OTP or RPMB; there is
 * no such storage in the machine yet, so the default returns the build option
 * MSOC_SB_MIN_RP_COUNT (0 unless set).
 */
uint32_t msoc_sb_min_rp_count(const char *name);

#endif /* MSOC_SECURE_BOOT_H */
