/*
 * Mbed TLS configuration of the msoc boot stages: what one ECDSA P-384 / SHA-384
 * verification needs, nothing else (no X.509, no PK layer, no RNG).
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef MSOC_MBEDTLS_CONFIG_H
#define MSOC_MBEDTLS_CONFIG_H

#define MBEDTLS_CONFIG_VERSION			0x03060500

/* no C library underneath: memory from a static buffer (memory_buffer_alloc) */
#define MBEDTLS_PLATFORM_C
#define MBEDTLS_PLATFORM_MEMORY
#define MBEDTLS_PLATFORM_NO_STD_FUNCTIONS
#define MBEDTLS_PLATFORM_SNPRINTF_ALT
#define MBEDTLS_PLATFORM_ZEROIZE_ALT		/* msoc_mbedtls_crypto.c: nothing here is secret */
#define MBEDTLS_MEMORY_BUFFER_ALLOC_C
#define MBEDTLS_MEMORY_ALIGN_MULTIPLE		8

#define MBEDTLS_BIGNUM_C
#define MBEDTLS_ECP_C
#define MBEDTLS_ECP_DP_SECP384R1_ENABLED
#define MBEDTLS_ECDSA_C
#define MBEDTLS_ASN1_PARSE_C		/* ecdsa.c needs both to build; the sign field holds */
#define MBEDTLS_ASN1_WRITE_C		/* raw r and s, so no DER is parsed at run time */

/* small tables instead of speed: one verification per image */
#define MBEDTLS_MPI_WINDOW_SIZE			1
#define MBEDTLS_MPI_MAX_SIZE			128
#define MBEDTLS_HAVE_ASM
#define MBEDTLS_ECP_NIST_OPTIM
#define MBEDTLS_ECP_WINDOW_SIZE			5
#define MBEDTLS_ECP_FIXED_POINT_OPTIM		1
/* no 128-bit division helper in the firmware's runtime */
#define MBEDTLS_NO_UDBL_DIVISION

#ifndef __ASSEMBLER__
#include <stdlib.h>
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize ("O2")
#endif
#endif

#endif /* MSOC_MBEDTLS_CONFIG_H */
