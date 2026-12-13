/*
 * Mbed TLS configuration for the host build of the boot chain's Mbed TLS backend
 * (scripts/fw_crypto_test.py --backend mbedtls): the algorithm options of
 * tfa/plat/msoc/include/msoc_mbedtls_config.h without the parts that belong to the
 * firmware's runtime.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HOST_MBEDTLS_CONFIG_H
#define HOST_MBEDTLS_CONFIG_H

#define MBEDTLS_PLATFORM_C
#define MBEDTLS_PLATFORM_MEMORY
#define MBEDTLS_MEMORY_BUFFER_ALLOC_C
#define MBEDTLS_PLATFORM_ZEROIZE_ALT

#define MBEDTLS_BIGNUM_C
#define MBEDTLS_ECP_C
#define MBEDTLS_ECP_DP_SECP384R1_ENABLED
#define MBEDTLS_ECDSA_C
#define MBEDTLS_ASN1_PARSE_C
#define MBEDTLS_ASN1_WRITE_C

#define MBEDTLS_MPI_WINDOW_SIZE			1
#define MBEDTLS_MPI_MAX_SIZE			128
#define MBEDTLS_HAVE_ASM
#define MBEDTLS_ECP_NIST_OPTIM
#define MBEDTLS_ECP_WINDOW_SIZE			5
#define MBEDTLS_ECP_FIXED_POINT_OPTIM		1

#endif /* HOST_MBEDTLS_CONFIG_H */
