/*
 * SHA-384 (FIPS 180-4) for the msoc boot chain: one call over one buffer.
 *
 * The boot ROM and EPBL hash every slot they load, 16 MiB in all, so this is where most of
 * their instructions go. The compression function is written for that: the eight working
 * variables and the sixteen schedule words stay in local variables for all 80 rounds, the
 * rounds are written out, and an aligned input is read a 64-bit word at a time. Nothing is
 * wiped afterwards: what is hashed here is public.
 *
 * Checked against the FIPS vectors and against another implementation on random input by
 * scripts/fw_crypto_test.sh, which builds this file for the host.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <stddef.h>
#include <stdint.h>

#include <msoc_crypto.h>

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize ("O2")
#endif

typedef uint64_t __attribute__((may_alias)) be64_word_t;

static const uint64_t K[80] = {
	0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
	0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
	0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
	0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
	0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
	0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
	0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
	0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
	0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
	0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
	0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
	0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
	0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
	0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
	0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
	0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
	0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
	0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
	0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
	0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL,
};

#define ROR(x, n)	(((x) >> (n)) | ((x) << (64 - (n))))
#define BSIG0(x)	(ROR(x, 28) ^ ROR(x, 34) ^ ROR(x, 39))
#define BSIG1(x)	(ROR(x, 14) ^ ROR(x, 18) ^ ROR(x, 41))
#define SSIG0(x)	(ROR(x, 1) ^ ROR(x, 8) ^ ((x) >> 7))
#define SSIG1(x)	(ROR(x, 19) ^ ROR(x, 61) ^ ((x) >> 6))

/* one round; the caller rotates the names of the working variables */
#define ROUND(a, b, c, d, e, f, g, h, k, w) do {				\
	uint64_t t1 = (h) + BSIG1(e) + (((e) & (f)) ^ (~(e) & (g))) + (k) + (w);	\
	uint64_t t2 = BSIG0(a) + (((a) & (b)) ^ ((a) & (c)) ^ ((b) & (c)));	\
	(d) += t1;								\
	(h) = t1 + t2;								\
} while (0)

/* schedule word for round i >= 16, kept in a ring of sixteen */
#define SCHED(w, i)								\
	((w)[(i) & 15] += SSIG1((w)[((i) - 2) & 15]) + (w)[((i) - 7) & 15] +	\
			  SSIG0((w)[((i) - 15) & 15]))

#define ROUNDS8(i, W)								\
	ROUND(a, b, c, d, e, f, g, h, K[(i) + 0], W((i) + 0));			\
	ROUND(h, a, b, c, d, e, f, g, K[(i) + 1], W((i) + 1));			\
	ROUND(g, h, a, b, c, d, e, f, K[(i) + 2], W((i) + 2));			\
	ROUND(f, g, h, a, b, c, d, e, K[(i) + 3], W((i) + 3));			\
	ROUND(e, f, g, h, a, b, c, d, K[(i) + 4], W((i) + 4));			\
	ROUND(d, e, f, g, h, a, b, c, K[(i) + 5], W((i) + 5));			\
	ROUND(c, d, e, f, g, h, a, b, K[(i) + 6], W((i) + 6));			\
	ROUND(b, c, d, e, f, g, h, a, K[(i) + 7], W((i) + 7))

#define W_FIRST(i)	(w[(i)])
#define W_NEXT(i)	SCHED(w, (i))

static void compress(uint64_t state[8], const uint8_t *p, size_t blocks)
{
	const int aligned = (((uintptr_t)p & 7U) == 0U);
	uint64_t w[16];

	while (blocks-- != 0U) {
		uint64_t a = state[0], b = state[1], c = state[2], d = state[3];
		uint64_t e = state[4], f = state[5], g = state[6], h = state[7];

		if (aligned) {
			const be64_word_t *q = (const be64_word_t *)p;

			for (int i = 0; i < 16; i++) {
				w[i] = __builtin_bswap64(q[i]);
			}
		} else {
			for (int i = 0; i < 16; i++) {
				const uint8_t *q = p + (8 * i);

				w[i] = ((uint64_t)q[0] << 56) | ((uint64_t)q[1] << 48) |
				       ((uint64_t)q[2] << 40) | ((uint64_t)q[3] << 32) |
				       ((uint64_t)q[4] << 24) | ((uint64_t)q[5] << 16) |
				       ((uint64_t)q[6] << 8) | (uint64_t)q[7];
			}
		}

		ROUNDS8(0, W_FIRST);
		ROUNDS8(8, W_FIRST);
		ROUNDS8(16, W_NEXT);
		ROUNDS8(24, W_NEXT);
		ROUNDS8(32, W_NEXT);
		ROUNDS8(40, W_NEXT);
		ROUNDS8(48, W_NEXT);
		ROUNDS8(56, W_NEXT);
		ROUNDS8(64, W_NEXT);
		ROUNDS8(72, W_NEXT);

		state[0] += a;
		state[1] += b;
		state[2] += c;
		state[3] += d;
		state[4] += e;
		state[5] += f;
		state[6] += g;
		state[7] += h;
		p += 128;
	}
}

void msoc_sha384(const void *data, size_t len, uint8_t out[MSOC_SHA384_LEN])
{
	uint64_t state[8] = {
		0xcbbb9d5dc1059ed8ULL, 0x629a292a367cd507ULL, 0x9159015a3070dd17ULL,
		0x152fecd8f70e5939ULL, 0x67332667ffc00b31ULL, 0x8eb44a8768581511ULL,
		0xdb0c2e0d64f98fa7ULL, 0x47b5481dbefa4fa4ULL,
	};
	uint8_t last[256] __attribute__((aligned(8)));
	const uint8_t *p = data;
	const size_t blocks = len / 128U;
	const size_t rest = len % 128U;
	const size_t tail = (rest < 112U) ? 128U : 256U;	/* 0x80, zeros, 128-bit length */
	const uint64_t bits_hi = (uint64_t)len >> 61;
	const uint64_t bits_lo = (uint64_t)len << 3;

	compress(state, p, blocks);

	for (size_t i = 0; i < rest; i++) {
		last[i] = p[(blocks * 128U) + i];
	}
	last[rest] = 0x80U;
	for (size_t i = rest + 1U; i < tail - 16U; i++) {
		last[i] = 0U;
	}
	for (int i = 0; i < 8; i++) {
		last[tail - 16U + (size_t)i] = (uint8_t)(bits_hi >> (56 - (8 * i)));
		last[tail - 8U + (size_t)i] = (uint8_t)(bits_lo >> (56 - (8 * i)));
	}
	compress(state, last, tail / 128U);

	for (int i = 0; i < 6; i++) {
		for (int j = 0; j < 8; j++) {
			out[(8 * i) + j] = (uint8_t)(state[i] >> (56 - (8 * j)));
		}
	}
}
