/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * The wrapped keys of FMP: what becomes of a request. Input and output only; keys come from
 * the caller, the system from fmp_crypto.h.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <fmp_kw_msg.h>

#define FMP_KW_KEY_BYTES 32
#define FMP_KW_IV_BYTES 12

/*
 * How many keys one boot may prepare. They all use the one IV that FMP has. GCM-SIV allows
 * that, with a margin that shrinks with the square of the number: 2^20 leave about 2^-80.
 */
#define FMP_KW_MAX_PREPARED (1u << 20)

struct fmp_kw {
    /* new at every boot */
    uint8_t pbk[FMP_KW_KEY_BYTES]; /* wraps the encryption keys; FMP has it as well */
    uint8_t iv[FMP_KW_IV_BYTES];
    uint8_t secret_key[FMP_KW_KEY_BYTES]; /* wraps the software secrets; nobody else has it */
    /* the same at every boot */
    uint8_t storage_key[FMP_KW_KEY_BYTES];
    bool have_storage_key;
    bool ready; /* FMP has pbk and iv */
    uint32_t prepared;
};

/* the caller's: fills storage_key when it is first needed */
bool fmp_kw_get_storage_key(uint8_t key[FMP_KW_KEY_BYTES]);

/* answers @msg in place */
void fmp_kw_handle(struct fmp_kw* kw, struct fmp_kw_msg* msg);
