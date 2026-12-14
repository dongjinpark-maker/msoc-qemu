/*
 * msoc: entropy for the SMCCC TRNG service of EL3_Monitor (TRNG_SUPPORT).
 *
 * Trusty of the Android 17 release takes its entropy from the TRNG calls (TRNG_VERSION,
 * TRNG_FEATURES, TRNG_RND) and panics without them; Hafnium forwards those calls of the
 * Trusty partition to EL3 (smc_whitelist in project/msoc-hafnium/tos_fw_config.dts).
 *
 * The machine has no TRNG block yet. Until the RoT model has one, the entropy comes from the
 * CPU's random number instruction (FEAT_RNG, RNDR), which QEMU answers from the host's random
 * source. Without FEAT_RNG there is no entropy: the service reports failure and Trusty stops,
 * instead of running on predictable numbers.
 */
#include <stdbool.h>
#include <stdint.h>

#include <arch_features.h>
#include <arch_helpers.h>
#include <common/debug.h>
#include <lib/smccc.h>
#include <plat/common/plat_trng.h>
#include <smccc_helpers.h>

/* UUID of this TRNG implementation (TRNG_GET_UUID), made for msoc */
DEFINE_SVC_UUID2(msoc_trng_uuid,
	0x730a156f, 0xffcb, 0x4766, 0xae, 0xc6,
	0x0e, 0xb7, 0xdf, 0x76, 0xbc, 0x67
);
uuid_t plat_trng_uuid;

bool plat_get_entropy(uint64_t *out)
{
	if (!is_feat_rng_supported()) {
		return false;
	}
	*out = read_rndr();
	return true;
}

void plat_entropy_setup(void)
{
	uint64_t unused;

	plat_trng_uuid = msoc_trng_uuid;
	if (!plat_get_entropy(&unused)) {
		ERROR("msoc: no entropy source (FEAT_RNG), the TRNG service will fail\n");
	}
}
