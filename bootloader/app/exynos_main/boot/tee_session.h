/*
 * What the bootloader asks the TEE for before the kernel starts (tee_session.c).
 */
#pragma once

#include <boot.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* what the TEE's KeyMint gets from the bootloader (its legacy SetBootParams and
   ConfigureBootPatchlevel) */
struct tee_keymint_boot {
    const struct boot_rot *rot;
    uint32_t os_version;            /* AABBCC, from the boot image header */
    uint32_t os_patchlevel;         /* YYYYMM, from the boot image header */
};

struct tee_boot_info {
    /* hwbcc: { 1: CDI_Attest, 2: CDI_Seal, 3: DICE chain } for this stage */
    uint8_t dice_handover[4096];
    size_t dice_handover_size;
    /* Secretkeeper's identity: a CBOR COSE_Key */
    uint8_t secretkeeper_key[256];
    size_t secretkeeper_key_size;
    /* the TEE's KeyMint took the root of trust */
    bool keymint_rot;
};

/* 0 when the DICE artifacts came; the Secretkeeper key and the KeyMint part are optional */
int tee_boot_session(struct tee_boot_info *info, bool want_secretkeeper,
                     const struct tee_keymint_boot *km);
