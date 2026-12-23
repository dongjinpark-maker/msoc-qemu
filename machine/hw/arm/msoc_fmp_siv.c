/*
 * AES-256-GCM-SIV (RFC 8452), opening only: how FMP of the msoc machine unwraps a storage key.
 *
 * QEMU's crypto API has no authenticated encryption. The input is one key of 64 bytes, so
 * nothing here is made for speed.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "crypto/aes.h"
#include "hw/arm/msoc_ufs.h"

#define BLOCK   16

typedef struct {
    uint64_t lo, hi;        /* bit 0 of lo is x^0 */
} Element;

/* a * b * x^-128 modulo x^128 + x^127 + x^126 + x^121 + 1 */
static Element dot(Element a, Element b)
{
    Element r = { 0, 0 };

    for (int i = 0; i < 128; i++) {
        bool odd;

        if ((i < 64 ? a.lo >> i : a.hi >> (i - 64)) & 1) {
            r.lo ^= b.lo;
            r.hi ^= b.hi;
        }
        /* divided by x; an odd element is made even by adding the modulus first */
        odd = r.lo & 1;
        r.lo = r.lo >> 1 | r.hi << 63;
        r.hi >>= 1;
        if (odd) {
            r.hi ^= 0xe100000000000000ULL;
        }
    }
    return r;
}

static Element load(const uint8_t *p)
{
    return (Element){ ldq_le_p(p), ldq_le_p(p + 8) };
}

static void derive_keys(const uint8_t *key, const uint8_t *nonce, uint8_t *auth, uint8_t *enc)
{
    AES_KEY k;
    uint8_t in[BLOCK], out[BLOCK];

    AES_set_encrypt_key(key, 256, &k);
    memcpy(in + 4, nonce, MSOC_FMP_IV_BYTES);
    for (uint32_t i = 0; i < 6; i++) {
        stl_le_p(in, i);
        AES_encrypt(in, out, &k);
        memcpy(i < 2 ? auth + i * 8 : enc + (i - 2) * 8, out, 8);
    }
    memset(&k, 0, sizeof(k));
    memset(out, 0, sizeof(out));
}

/*
 * Opens @len bytes (whole blocks) at @data in place, without additional data. Returns false,
 * with @data cleared, if @tag does not fit.
 */
bool msoc_fmp_siv_open(const uint8_t *key, const uint8_t *nonce, uint8_t *data, size_t len,
                       const uint8_t *tag)
{
    uint8_t auth[16], enc[32], ctr[BLOCK], block[BLOCK];
    Element h, s = { 0, 0 };
    uint32_t count;
    uint8_t diff = 0;
    AES_KEY k;

    assert(len % BLOCK == 0);
    derive_keys(key, nonce, auth, enc);
    AES_set_encrypt_key(enc, 256, &k);

    memcpy(ctr, tag, BLOCK);
    ctr[15] |= 0x80;
    count = ldl_le_p(ctr);
    h = load(auth);
    for (size_t off = 0; off < len; off += BLOCK) {
        Element x;

        stl_le_p(ctr, count++);
        AES_encrypt(ctr, block, &k);
        for (int i = 0; i < BLOCK; i++) {
            data[off + i] ^= block[i];
        }
        x = load(data + off);
        s = dot((Element){ s.lo ^ x.lo, s.hi ^ x.hi }, h);
    }
    s.hi ^= len * 8;        /* the lengths: 0 bits of additional data, len * 8 of plaintext */
    s = dot(s, h);

    stq_le_p(block, s.lo);
    stq_le_p(block + 8, s.hi);
    for (int i = 0; i < MSOC_FMP_IV_BYTES; i++) {
        block[i] ^= nonce[i];
    }
    block[15] &= 0x7f;
    AES_encrypt(block, block, &k);
    for (int i = 0; i < BLOCK; i++) {
        diff |= block[i] ^ tag[i];
    }

    memset(&k, 0, sizeof(k));
    memset(auth, 0, sizeof(auth));
    memset(enc, 0, sizeof(enc));
    memset(block, 0, sizeof(block));
    if (diff) {
        memset(data, 0, len);
    }
    return diff == 0;
}
