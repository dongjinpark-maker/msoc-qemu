/*
 * libavb's SHA-512 and RSA verification for BL1 and BL2, built as one unit, and the few
 * system functions libavb expects from its environment.
 *
 * libavb is not written for TF-A's warning set, so the sources are included here under
 * relaxed diagnostics instead of being listed in the makefile.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <common/debug.h>
#include <lib/utils_def.h>

#define AVB_COMPILATION

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wmissing-prototypes"
#pragma GCC diagnostic ignored "-Wmissing-declarations"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wredundant-decls"
#pragma GCC diagnostic ignored "-Wcast-align"
#pragma GCC diagnostic ignored "-Wunused-function"

#include <libavb/avb_sysdeps.h>

#include <libavb/avb_util.c>
#include <libavb/avb_crypto.c>
#include <libavb/avb_rsa.c>
#include <libavb/crypto/sha512_impl.c>

#pragma GCC diagnostic pop

#include <msoc_crypto.h>

#include <msoc_root_pubkey.h>
#include <msoc_secure_boot.h>

_Static_assert(MSOC_ROOT_SIGN_TYPE == MSOC_SIGN_TYPE_RSA4096_SHA512,
	       "root key and MSOC_SIGN_ALG=rsa4096 do not match");

#define SHA512_LEN	64U

/* @key: libavb's public key format (key bits, n0inv, modulus, rr) */
bool msoc_crypto_verify(const uint8_t *key, size_t key_len,
			const uint8_t *sig, size_t sig_len,
			const void *data, size_t len)
{
	AvbSHA512Ctx ctx;

	avb_sha512_init(&ctx);
	avb_sha512_update(&ctx, data, len);
	return avb_rsa_verify(AVB_ALGORITHM_TYPE_SHA512_RSA4096, key, key_len, sig, sig_len,
			      avb_sha512_final(&ctx), SHA512_LEN);
}

/*
 * Memory for one signature check: the parsed key and four numbers of the key's size
 * (about 3.1 KB for RSA-4096). libavb frees everything before avb_rsa_verify() returns, so
 * the pool is empty again when the last block is freed.
 */
static uint8_t avb_pool[8192] __aligned(16);
static size_t avb_pool_used;
static unsigned int avb_pool_blocks;

void *avb_malloc_(size_t size)
{
	void *p;

	size = round_up(size, 16U);
	if (size > (sizeof(avb_pool) - avb_pool_used)) {
		return NULL;
	}
	p = &avb_pool[avb_pool_used];
	avb_pool_used += size;
	avb_pool_blocks++;
	return p;
}

void avb_free(void *ptr)
{
	if ((ptr != NULL) && (--avb_pool_blocks == 0U)) {
		avb_pool_used = 0U;
	}
}

int avb_memcmp(const void *src1, const void *src2, size_t n)
{
	return memcmp(src1, src2, n);
}

void *avb_memcpy(void *dest, const void *src, size_t n)
{
	return memcpy(dest, src, n);
}

void *avb_memset(void *dest, const int c, size_t n)
{
	return memset(dest, c, n);
}

int avb_strcmp(const char *s1, const char *s2)
{
	return strcmp(s1, s2);
}

int avb_strncmp(const char *s1, const char *s2, size_t n)
{
	return strncmp(s1, s2, n);
}

size_t avb_strlen(const char *str)
{
	return strlen(str);
}

void avb_print(const char *message)
{
	ERROR("avb: %s", message);
}

/* libavb passes a message in pieces ("file", ":", "line", ": ", "ERROR: ", text) */
void avb_printv(const char *message, ...)
{
	char line[160];
	va_list ap;
	const char *m;

	line[0] = '\0';
	va_start(ap, message);
	for (m = message; m != NULL; m = va_arg(ap, const char *)) {
		(void)strlcat(line, m, sizeof(line));
	}
	va_end(ap);
	ERROR("avb: %s", line);
}

void avb_printf(const char *fmt, ...)
{
	/* libavb's own messages go through avb_print()/avb_printv() */
}

void avb_abort(void)
{
	panic();
}

uint32_t avb_div_by_10(uint64_t *dividend)
{
	uint32_t rem = (uint32_t)(*dividend % 10U);

	*dividend /= 10U;
	return rem;
}
