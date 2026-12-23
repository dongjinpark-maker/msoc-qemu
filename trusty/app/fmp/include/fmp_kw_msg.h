/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/*
 * Messages between the kernel (modules/fmp_kw) and the owner of FMP's wrapping keys (the FMP
 * trusted app). One request, one response, of the same fixed size, little-endian. Nothing here
 * depends on the transport: with the keys in a root of trust of its own the same messages go
 * through its mailbox.
 */
#ifndef FMP_KW_MSG_H
#define FMP_KW_MSG_H

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#endif

#define FMP_KW_PORT "com.android.trusty.fmp" /* on TIPC */
#define FMP_KW_MSG_VERSION 1

/* sizes of the keys, and what a command takes and gives */
#define FMP_KW_CLASS_KEY_BYTES 32
#define FMP_KW_LT_BYTES 64   /* wrapped for storage */
#define FMP_KW_EPH_BYTES 128 /* wrapped until the next boot */
#define FMP_KW_SW_SECRET_BYTES 32

enum fmp_kw_cmd {
    FMP_KW_GENERATE = 1,         /* nothing -> LT */
    FMP_KW_IMPORT = 2,           /* class key -> LT */
    FMP_KW_PREPARE = 3,          /* LT -> EPH */
    FMP_KW_DERIVE_SW_SECRET = 4, /* EPH -> software secret */
};
#define FMP_KW_RESPONSE 0x80000000u /* set in the cmd of a response */

enum fmp_kw_status {
    FMP_KW_OK = 0,
    FMP_KW_BAD_KEY = 1,     /* the wrapped key is not one of ours, or of another boot */
    FMP_KW_BAD_REQUEST = 2, /* version, command, length */
    FMP_KW_NOT_READY = 3,   /* FMP has no wrapping key of this app */
    FMP_KW_FAILED = 4,      /* anything else */
};

struct fmp_kw_msg {
    uint32_t version;
    uint32_t seq; /* the response has that of its request */
    uint32_t cmd;
    uint32_t status; /* 0 in a request */
    uint32_t len;    /* bytes used in data, the rest is 0 */
    uint8_t data[FMP_KW_EPH_BYTES];
};

#endif
