/*
 * What the bootloader asks the TEE for before the kernel starts (tee_session.c).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct tee_boot_info {
    /* hwbcc: { 1: CDI_Attest, 2: CDI_Seal, 3: DICE chain } for this stage */
    uint8_t dice_handover[4096];
    size_t dice_handover_size;
    /* Secretkeeper's identity: a CBOR COSE_Key */
    uint8_t secretkeeper_key[256];
    size_t secretkeeper_key_size;
};

/* 0 when the DICE artifacts came; the Secretkeeper key is optional */
int tee_boot_session(struct tee_boot_info *info, bool want_secretkeeper);
