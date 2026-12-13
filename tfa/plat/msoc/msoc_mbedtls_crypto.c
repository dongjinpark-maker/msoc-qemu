/*
 * msoc boot chain: ECDSA P-384 with Mbed TLS over SHA-384 from msoc_sha384.c
 * (include/msoc_crypto.h).
 *
 * Key: the public point, uncompressed (0x04 | X | Y, 97 bytes). Signature: r and s as
 * 48-byte big-endian numbers at the start of the sign field; the rest of the field is zero.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <string.h>

#include <mbedtls/bignum.h>
#include <mbedtls/ecdsa.h>
#include <mbedtls/ecp.h>
#include <mbedtls/memory_buffer_alloc.h>
#include <mbedtls/platform_util.h>

#include <msoc_crypto.h>
#include <msoc_root_pubkey.h>
#include <msoc_secure_boot.h>

_Static_assert(MSOC_ROOT_SIGN_TYPE == MSOC_SIGN_TYPE_ECDSA384_SHA384,
	       "root key and MSOC_SIGN_ALG=ecdsa-p384 do not match");

#define P384_LEN	48U

/*
 * Mbed TLS wipes its temporaries with this, the working state of the hash after every block
 * among them (720 bytes per 128 bytes of image). The boot chain only verifies: the images,
 * the public key and the signatures are all public, so there is nothing to wipe.
 */
void mbedtls_platform_zeroize(void *buf, size_t len)
{
	(void)buf;
	(void)len;
}

/* Working memory of Mbed TLS for one verification; everything is freed again after it. */
static unsigned char mbedtls_heap[32 * 1024];

bool msoc_crypto_verify(const uint8_t *key, size_t key_len,
			const uint8_t *sig, size_t sig_len,
			const void *data, size_t len)
{
	static bool heap_ready;
	unsigned char hash[MSOC_SHA384_LEN];
	mbedtls_ecp_group grp;
	mbedtls_ecp_point q;
	mbedtls_mpi r, s;
	bool ok = false;

	if ((key_len != (1U + (2U * P384_LEN))) || (sig_len < (2U * P384_LEN))) {
		return false;
	}
	for (size_t i = 2U * P384_LEN; i < sig_len; i++) {
		if (sig[i] != 0U) {
			return false;	/* nothing may hide behind r and s */
		}
	}
	if (!heap_ready) {
		mbedtls_memory_buffer_alloc_init(mbedtls_heap, sizeof(mbedtls_heap));
		heap_ready = true;
	}
	msoc_sha384(data, len, hash);

	mbedtls_ecp_group_init(&grp);
	mbedtls_ecp_point_init(&q);
	mbedtls_mpi_init(&r);
	mbedtls_mpi_init(&s);
	if ((mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_SECP384R1) == 0) &&
	    (mbedtls_ecp_point_read_binary(&grp, &q, key, key_len) == 0) &&
	    (mbedtls_ecp_check_pubkey(&grp, &q) == 0) &&
	    (mbedtls_mpi_read_binary(&r, sig, P384_LEN) == 0) &&
	    (mbedtls_mpi_read_binary(&s, sig + P384_LEN, P384_LEN) == 0) &&
	    (mbedtls_ecdsa_verify(&grp, hash, sizeof(hash), &q, &r, &s) == 0)) {
		ok = true;
	}
	mbedtls_mpi_free(&s);
	mbedtls_mpi_free(&r);
	mbedtls_ecp_point_free(&q);
	mbedtls_ecp_group_free(&grp);
	return ok;
}
