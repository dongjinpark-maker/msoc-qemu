/*
 * msoc boot chain: ECDSA P-384 verification over SHA-384 (include/msoc_crypto.h).
 *
 * Key: the public point, uncompressed (0x04 | X | Y, 97 bytes). Signature: r and s as
 * 48-byte big-endian numbers at the start of the sign field; the rest of the field is zero.
 *
 * Written for the boot stages, which verify and never sign: everything handled here is
 * public (image, key, signature), so nothing is constant-time and nothing is wiped. Numbers
 * are six 64-bit limbs, least significant first, without allocation. Multiplication is
 * Montgomery multiplication, the same routine for the field prime p and the group order n.
 * Points are in projective coordinates and are added and doubled with the complete formulas
 * of Renes, Costello and Batina for a = -3 ("Complete addition formulas for prime order
 * elliptic curves", 2015, algorithms 4 and 6): they have no exceptional cases, so the point
 * at infinity and equal or opposite operands need no code of their own. u1*G + u2*Q is
 * computed in one pass with 4-bit windows over both scalars.
 *
 * Checked on the host by scripts/fw_crypto_test.py: signatures made by OpenSSL, changed and
 * malformed inputs, and the Wycheproof vectors for this curve and hash.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <msoc_crypto.h>
#include <msoc_root_pubkey.h>
#include <msoc_secure_boot.h>

_Static_assert(MSOC_ROOT_SIGN_TYPE == MSOC_SIGN_TYPE_ECDSA384_SHA384,
	       "root key and MSOC_SIGN_ALG=ecdsa-p384 do not match");

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize ("O2")
#endif

#define LIMBS		6
#define P384_LEN	48U

typedef unsigned __int128 u128;
typedef uint64_t num[LIMBS];

struct modulus {
	num m;		/* the modulus */
	uint64_t n0;	/* -1 / m mod 2^64 */
	num rr;		/* R^2 mod m, R = 2^384 */
	num one;	/* R mod m: 1 in Montgomery form */
	num m_minus_2;	/* exponent of the inversion */
};

static const struct modulus mod_p = {
	{ 0x00000000ffffffffULL, 0xffffffff00000000ULL, 0xfffffffffffffffeULL,
	  0xffffffffffffffffULL, 0xffffffffffffffffULL, 0xffffffffffffffffULL },
	0x0000000100000001ULL,
	{ 0xfffffffe00000001ULL, 0x0000000200000000ULL, 0xfffffffe00000000ULL,
	  0x0000000200000000ULL, 0x0000000000000001ULL, 0x0000000000000000ULL },
	{ 0xffffffff00000001ULL, 0x00000000ffffffffULL, 0x0000000000000001ULL,
	  0x0000000000000000ULL, 0x0000000000000000ULL, 0x0000000000000000ULL },
	{ 0x00000000fffffffdULL, 0xffffffff00000000ULL, 0xfffffffffffffffeULL,
	  0xffffffffffffffffULL, 0xffffffffffffffffULL, 0xffffffffffffffffULL },
};

static const struct modulus mod_n = {
	{ 0xecec196accc52973ULL, 0x581a0db248b0a77aULL, 0xc7634d81f4372ddfULL,
	  0xffffffffffffffffULL, 0xffffffffffffffffULL, 0xffffffffffffffffULL },
	0x6ed46089e88fdc45ULL,
	{ 0x2d319b2419b409a9ULL, 0xff3d81e5df1aa419ULL, 0xbc3e483afcb82947ULL,
	  0xd40d49174aab1cc5ULL, 0x3fb05b7a28266895ULL, 0x0c84ee012b39bf21ULL },
	{ 0x1313e695333ad68dULL, 0xa7e5f24db74f5885ULL, 0x389cb27e0bc8d220ULL,
	  0x0000000000000000ULL, 0x0000000000000000ULL, 0x0000000000000000ULL },
	{ 0xecec196accc52971ULL, 0x581a0db248b0a77aULL, 0xc7634d81f4372ddfULL,
	  0xffffffffffffffffULL, 0xffffffffffffffffULL, 0xffffffffffffffffULL },
};

/* p - n: an x coordinate below it has two candidates for r */
static const num p_minus_n = {
	0x1313e696333ad68cULL, 0xa7e5f24cb74f5885ULL, 0x389cb27e0bc8d21fULL,
	0x0000000000000000ULL, 0x0000000000000000ULL, 0x0000000000000000ULL,
};

/* curve constant b and the base point, in Montgomery form mod p */
static const num curve_b = {
	0x081188719d412dccULL, 0xf729add87a4c32ecULL, 0x77f2209b1920022eULL,
	0xe3374bee94938ae2ULL, 0xb62b21f41f022094ULL, 0xcd08114b604fbff9ULL,
};
static const num base_x = {
	0x3dd0756649c0b528ULL, 0x20e378e2a0d6ce38ULL, 0x879c3afc541b4d6eULL,
	0x6454868459a30effULL, 0x812ff723614ede2bULL, 0x4d3aadc2299e1513ULL,
};
static const num base_y = {
	0x23043dad4b03a4feULL, 0xa1bfa8bf7bb4a9acULL, 0x8bade7562e83b050ULL,
	0xc6c3521968f4ffd9ULL, 0xdd8002263969a840ULL, 0x2b78abc25a15c5e9ULL,
};

struct point {
	num x, y, z;	/* projective: (x/z, y/z); z = 0 is the point at infinity */
};

/* ---------------------------------------------------------------- numbers */

static void num_copy(num r, const num a)
{
	for (int i = 0; i < LIMBS; i++) {
		r[i] = a[i];
	}
}

static bool num_is_zero(const num a)
{
	uint64_t x = 0;

	for (int i = 0; i < LIMBS; i++) {
		x |= a[i];
	}
	return x == 0U;
}

static bool num_equal(const num a, const num b)
{
	uint64_t x = 0;

	for (int i = 0; i < LIMBS; i++) {
		x |= a[i] ^ b[i];
	}
	return x == 0U;
}

/* a < b */
static bool num_less(const num a, const num b)
{
	for (int i = LIMBS - 1; i >= 0; i--) {
		if (a[i] != b[i]) {
			return a[i] < b[i];
		}
	}
	return false;
}

/* r = a + b, returns the carry */
static uint64_t num_add(num r, const num a, const num b)
{
	u128 c = 0;

	for (int i = 0; i < LIMBS; i++) {
		c += (u128)a[i] + b[i];
		r[i] = (uint64_t)c;
		c >>= 64;
	}
	return (uint64_t)c;
}

/* r = a - b, returns the borrow */
static uint64_t num_sub(num r, const num a, const num b)
{
	uint64_t borrow = 0;

	for (int i = 0; i < LIMBS; i++) {
		u128 d = (u128)a[i] - b[i] - borrow;

		r[i] = (uint64_t)d;
		borrow = (uint64_t)(d >> 64) & 1U;
	}
	return borrow;
}

static void num_from_be(num r, const uint8_t *in)
{
	for (int i = 0; i < LIMBS; i++) {
		const uint8_t *q = in + (8 * (LIMBS - 1 - i));

		r[i] = ((uint64_t)q[0] << 56) | ((uint64_t)q[1] << 48) | ((uint64_t)q[2] << 40) |
		       ((uint64_t)q[3] << 32) | ((uint64_t)q[4] << 24) | ((uint64_t)q[5] << 16) |
		       ((uint64_t)q[6] << 8) | (uint64_t)q[7];
	}
}

/* ---------------------------------------------------------------- arithmetic mod m */

/* r = a + b mod m, for a, b < m */
static void mod_add(num r, const num a, const num b, const struct modulus *M)
{
	num t;
	uint64_t carry = num_add(r, a, b);
	uint64_t borrow = num_sub(t, r, M->m);

	if ((carry != 0U) || (borrow == 0U)) {
		num_copy(r, t);
	}
}

/* r = a - b mod m, for a, b < m */
static void mod_sub(num r, const num a, const num b, const struct modulus *M)
{
	if (num_sub(r, a, b) != 0U) {
		(void)num_add(r, r, M->m);
	}
}

/* t[0..6] += a * b; the caller's t[7] takes the carry out of t[6] */
#define MUL_ADD_STEP(j)	do {						\
	c += ((u128)a[j] * bi) + t[j];					\
	t[j] = (uint64_t)c;						\
	c >>= 64;							\
} while (0)

/* t += m * q and one limb down: the low limb becomes zero by the choice of q */
#define RED_STEP(j)	do {						\
	c += ((u128)M->m[j] * q) + t[j];				\
	t[(j) - 1] = (uint64_t)c;					\
	c >>= 64;							\
} while (0)

/* Montgomery product: r = a * b / R mod m, for a, b < m. r may be a or b. */
static void mont_mul(num r, const num a, const num b, const struct modulus *M)
{
	uint64_t t[LIMBS + 2] = { 0 };
	num d;

	for (int i = 0; i < LIMBS; i++) {
		const uint64_t bi = b[i];
		uint64_t q;
		u128 c = 0;

		MUL_ADD_STEP(0);
		MUL_ADD_STEP(1);
		MUL_ADD_STEP(2);
		MUL_ADD_STEP(3);
		MUL_ADD_STEP(4);
		MUL_ADD_STEP(5);
		c += t[LIMBS];
		t[LIMBS] = (uint64_t)c;
		t[LIMBS + 1] = (uint64_t)(c >> 64);

		q = t[0] * M->n0;
		c = ((u128)M->m[0] * q) + t[0];
		c >>= 64;
		RED_STEP(1);
		RED_STEP(2);
		RED_STEP(3);
		RED_STEP(4);
		RED_STEP(5);
		c += t[LIMBS];
		t[LIMBS - 1] = (uint64_t)c;
		t[LIMBS] = t[LIMBS + 1] + (uint64_t)(c >> 64);
	}
	/* t < 2m: one subtraction at most */
	if ((num_sub(d, t, M->m) == 0U) || (t[LIMBS] != 0U)) {
		num_copy(r, d);
	} else {
		num_copy(r, t);
	}
}

/* r = a^e mod m in Montgomery form, 4 bits of the exponent at a time; e is not zero */
static void mont_pow(num r, const num a, const num e, const struct modulus *M)
{
	num table[16];
	num acc;
	bool started = false;

	num_copy(table[0], M->one);
	num_copy(table[1], a);
	for (int i = 2; i < 16; i++) {
		mont_mul(table[i], table[i - 1], a, M);
	}
	for (int i = (LIMBS * 16) - 1; i >= 0; i--) {
		const unsigned int digit = (unsigned int)(e[i / 16] >> (4 * (i % 16))) & 15U;

		if (started) {
			mont_mul(acc, acc, acc, M);
			mont_mul(acc, acc, acc, M);
			mont_mul(acc, acc, acc, M);
			mont_mul(acc, acc, acc, M);
			if (digit != 0U) {
				mont_mul(acc, acc, table[digit], M);
			}
		} else if (digit != 0U) {
			num_copy(acc, table[digit]);
			started = true;
		}
	}
	num_copy(r, acc);
}

/* ---------------------------------------------------------------- points */

#define F_MUL(r, a, b)	mont_mul(r, a, b, &mod_p)
#define F_ADD(r, a, b)	mod_add(r, a, b, &mod_p)
#define F_SUB(r, a, b)	mod_sub(r, a, b, &mod_p)

static void point_set_infinity(struct point *r)
{
	for (int i = 0; i < LIMBS; i++) {
		r->x[i] = 0U;
		r->z[i] = 0U;
	}
	num_copy(r->y, mod_p.one);
}

/* r = p1 + p2, any two points of the curve (Renes, Costello, Batina: algorithm 4) */
static void point_add(struct point *r, const struct point *p1, const struct point *p2)
{
	num t0, t1, t2, t3, t4, x3, y3, z3;

	F_MUL(t0, p1->x, p2->x);
	F_MUL(t1, p1->y, p2->y);
	F_MUL(t2, p1->z, p2->z);
	F_ADD(t3, p1->x, p1->y);
	F_ADD(t4, p2->x, p2->y);
	F_MUL(t3, t3, t4);
	F_ADD(t4, t0, t1);
	F_SUB(t3, t3, t4);
	F_ADD(t4, p1->y, p1->z);
	F_ADD(x3, p2->y, p2->z);
	F_MUL(t4, t4, x3);
	F_ADD(x3, t1, t2);
	F_SUB(t4, t4, x3);
	F_ADD(x3, p1->x, p1->z);
	F_ADD(y3, p2->x, p2->z);
	F_MUL(x3, x3, y3);
	F_ADD(y3, t0, t2);
	F_SUB(y3, x3, y3);
	F_MUL(z3, curve_b, t2);
	F_SUB(x3, y3, z3);
	F_ADD(z3, x3, x3);
	F_ADD(x3, x3, z3);
	F_SUB(z3, t1, x3);
	F_ADD(x3, t1, x3);
	F_MUL(y3, curve_b, y3);
	F_ADD(t1, t2, t2);
	F_ADD(t2, t1, t2);
	F_SUB(y3, y3, t2);
	F_SUB(y3, y3, t0);
	F_ADD(t1, y3, y3);
	F_ADD(y3, t1, y3);
	F_ADD(t1, t0, t0);
	F_ADD(t0, t1, t0);
	F_SUB(t0, t0, t2);
	F_MUL(t1, t4, y3);
	F_MUL(t2, t0, y3);
	F_MUL(y3, x3, z3);
	F_ADD(y3, y3, t2);
	F_MUL(x3, t3, x3);
	F_SUB(x3, x3, t1);
	F_MUL(z3, t4, z3);
	F_MUL(t1, t3, t0);
	F_ADD(z3, z3, t1);

	num_copy(r->x, x3);
	num_copy(r->y, y3);
	num_copy(r->z, z3);
}

/* r = 2 * p (the same paper, algorithm 6) */
static void point_double(struct point *r, const struct point *p)
{
	num t0, t1, t2, t3, x3, y3, z3;

	F_MUL(t0, p->x, p->x);
	F_MUL(t1, p->y, p->y);
	F_MUL(t2, p->z, p->z);
	F_MUL(t3, p->x, p->y);
	F_ADD(t3, t3, t3);
	F_MUL(z3, p->x, p->z);
	F_ADD(z3, z3, z3);
	F_MUL(y3, curve_b, t2);
	F_SUB(y3, y3, z3);
	F_ADD(x3, y3, y3);
	F_ADD(y3, x3, y3);
	F_SUB(x3, t1, y3);
	F_ADD(y3, t1, y3);
	F_MUL(y3, x3, y3);
	F_MUL(x3, x3, t3);
	F_ADD(t3, t2, t2);
	F_ADD(t2, t2, t3);
	F_MUL(z3, curve_b, z3);
	F_SUB(z3, z3, t2);
	F_SUB(z3, z3, t0);
	F_ADD(t3, z3, z3);
	F_ADD(z3, z3, t3);
	F_ADD(t3, t0, t0);
	F_ADD(t0, t3, t0);
	F_SUB(t0, t0, t2);
	F_MUL(t0, t0, z3);
	F_ADD(y3, y3, t0);
	F_MUL(t0, p->y, p->z);
	F_ADD(t0, t0, t0);
	F_MUL(z3, t0, z3);
	F_SUB(x3, x3, z3);
	F_MUL(z3, t0, t1);
	F_ADD(z3, z3, z3);
	F_ADD(z3, z3, z3);

	num_copy(r->x, x3);
	num_copy(r->y, y3);
	num_copy(r->z, z3);
}

/* table[i] = i * p for i = 0..15; p is affine, in Montgomery form */
static void point_table(struct point table[16], const num x, const num y)
{
	point_set_infinity(&table[0]);
	num_copy(table[1].x, x);
	num_copy(table[1].y, y);
	num_copy(table[1].z, mod_p.one);
	for (int i = 2; i < 16; i++) {
		point_add(&table[i], &table[i - 1], &table[1]);
	}
}

/* The two tables of one verification: 4.6 KiB, more than the stages have as stack. */
static struct point table_g[16], table_q[16];

/* r = u1 * G + u2 * Q; qx, qy: Q in Montgomery form */
static void double_scalar_mul(struct point *r, const num u1, const num u2,
			      const num qx, const num qy)
{
	struct point acc;
	bool started = false;

	point_table(table_g, base_x, base_y);
	point_table(table_q, qx, qy);
	point_set_infinity(&acc);
	for (int i = (LIMBS * 16) - 1; i >= 0; i--) {
		const unsigned int d1 = (unsigned int)(u1[i / 16] >> (4 * (i % 16))) & 15U;
		const unsigned int d2 = (unsigned int)(u2[i / 16] >> (4 * (i % 16))) & 15U;

		if (started) {
			point_double(&acc, &acc);
			point_double(&acc, &acc);
			point_double(&acc, &acc);
			point_double(&acc, &acc);
		}
		if (d1 != 0U) {
			point_add(&acc, &acc, &table_g[d1]);
			started = true;
		}
		if (d2 != 0U) {
			point_add(&acc, &acc, &table_q[d2]);
			started = true;
		}
	}
	*r = acc;
}

/* ---------------------------------------------------------------- ECDSA */

bool msoc_crypto_verify(const uint8_t *key, size_t key_len,
			const uint8_t *sig, size_t sig_len,
			const void *data, size_t len)
{
	uint8_t hash[MSOC_SHA384_LEN];
	num qx, qy, r, s, e, w, u1, u2, t, lhs;
	struct point sum;

	if ((key_len != (1U + (2U * P384_LEN))) || (sig_len < (2U * P384_LEN)) || (key[0] != 0x04U)) {
		return false;
	}
	for (size_t i = 2U * P384_LEN; i < sig_len; i++) {
		if (sig[i] != 0U) {
			return false;	/* nothing may hide behind r and s */
		}
	}

	/* the key: coordinates below p, on the curve y^2 = x^3 - 3x + b */
	num_from_be(qx, key + 1U);
	num_from_be(qy, key + 1U + P384_LEN);
	if (!num_less(qx, mod_p.m) || !num_less(qy, mod_p.m)) {
		return false;
	}
	F_MUL(qx, qx, mod_p.rr);
	F_MUL(qy, qy, mod_p.rr);
	F_MUL(lhs, qy, qy);
	F_MUL(t, qx, qx);
	F_MUL(t, t, qx);
	F_SUB(t, t, qx);
	F_SUB(t, t, qx);
	F_SUB(t, t, qx);
	F_ADD(t, t, curve_b);
	if (!num_equal(lhs, t)) {
		return false;
	}

	/* 1 <= r, s < n */
	num_from_be(r, sig);
	num_from_be(s, sig + P384_LEN);
	if (num_is_zero(r) || num_is_zero(s) || !num_less(r, mod_n.m) || !num_less(s, mod_n.m)) {
		return false;
	}

	/* e: the hash as a number, as long as n, taken mod n */
	msoc_sha384(data, len, hash);
	num_from_be(e, hash);
	if (!num_less(e, mod_n.m)) {
		(void)num_sub(e, e, mod_n.m);
	}

	/* w = 1/s, u1 = e * w, u2 = r * w (mod n); w is kept in Montgomery form */
	mont_mul(w, s, mod_n.rr, &mod_n);
	mont_pow(w, w, mod_n.m_minus_2, &mod_n);
	mont_mul(u1, e, w, &mod_n);
	mont_mul(u2, r, w, &mod_n);

	double_scalar_mul(&sum, u1, u2, qx, qy);
	if (num_is_zero(sum.z)) {
		return false;
	}

	/*
	 * The signature is good if the x coordinate of the sum, taken mod n, is r. The affine
	 * x is X/Z; rather than divide, compare X with r * Z, and with (r + n) * Z when r + n
	 * is still below p (then x can be r + n as well).
	 */
	F_MUL(t, r, mod_p.rr);
	F_MUL(t, t, sum.z);
	if (num_equal(t, sum.x)) {
		return true;
	}
	if (num_less(r, p_minus_n)) {
		(void)num_add(t, r, mod_n.m);
		F_MUL(t, t, mod_p.rr);
		F_MUL(t, t, sum.z);
		if (num_equal(t, sum.x)) {
			return true;
		}
	}
	return false;
}
