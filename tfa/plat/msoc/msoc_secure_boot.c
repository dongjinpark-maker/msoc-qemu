/*
 * Signature check of the images of the msoc boot chain. In TF-A's names: BL1 checks BL2;
 * BL2 checks BL31, BL32 and BL33. In the chain's names, as on the console: the iROM checks
 * BL1 and EPBL; EPBL checks BL2, EL3_Monitor, the secure world and LK.
 * Format: include/msoc_secure_boot.h.
 *
 * The algorithm is fixed when the stages are built, as a boot ROM fixes it: the root key
 * header names the sign type it belongs to, and include/msoc_crypto.h is implemented by the
 * matching backend.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <string.h>

#include <common/debug.h>
#include <lib/utils_def.h>

#include <msoc_crypto.h>
#include <msoc_root_pubkey.h>	/* generated: scripts/msoc_image.py pubkey */
#include <msoc_secure_boot.h>

/* Root keys in the format of the crypto backend. Index 0 is the development key. */
static const struct {
	const uint8_t *key;
	size_t len;
} root_keys[] = {
	{ msoc_root_pubkey, sizeof(msoc_root_pubkey) },
};

/*
 * No OTP or RPMB in the machine yet: the minimum is a build option (MSOC_SB_MIN_RP_COUNT,
 * default 0), the same for all images.
 */
#pragma weak msoc_sb_min_rp_count
uint32_t msoc_sb_min_rp_count(const char *name)
{
	return MSOC_SB_MIN_RP_COUNT;
}

int msoc_sb_verify_slot(const char *name, uintptr_t base, size_t size)
{
	const struct msoc_sign_field *sf;

	if (size <= sizeof(*sf)) {
		ERROR("SB: %s: slot too small\n", name);
		return -1;
	}
	sf = (const struct msoc_sign_field *)(base + size - sizeof(*sf));

	if (sf->sign_type != MSOC_ROOT_SIGN_TYPE) {
		ERROR("SB: %s: sign type %u, this boot chain takes type %u\n", name,
		      sf->sign_type, MSOC_ROOT_SIGN_TYPE);
		return -1;
	}
	if ((sf->key_type != MSOC_KEY_TYPE_ROOT) || (sf->key_index >= ARRAY_SIZE(root_keys))) {
		ERROR("SB: %s: no key of type %u, index %u\n", name, sf->key_type, sf->key_index);
		return -1;
	}
	if (sf->rp_count < msoc_sb_min_rp_count(name)) {
		ERROR("SB: %s: rollback count %u is below the minimum %u\n", name, sf->rp_count,
		      msoc_sb_min_rp_count(name));
		return -1;
	}

	/* the image, its padding and the four words in front of the signature */
	if (!msoc_crypto_verify(root_keys[sf->key_index].key, root_keys[sf->key_index].len,
				sf->sign, MSOC_SB_SIGN_LEN,
				(const void *)base, size - MSOC_SB_SIGN_LEN)) {
		ERROR("SB: %s: signature verification failed\n", name);
		return -1;
	}

	NOTICE("SB: %s: signature OK (%s, key %u/%u, rollback count %u)\n", name,
	       MSOC_ROOT_SIGN_NAME, sf->key_type, sf->key_index, sf->rp_count);
	return 0;
}
