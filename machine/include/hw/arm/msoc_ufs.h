/*
 * BLK_UFS of the "msoc" machine (machine/hw/arm/msoc_ufs.c).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_MSOC_UFS_H
#define HW_ARM_MSOC_UFS_H

#include "hw/core/sysbus.h"
#include "qom/object.h"
#include "hw/ufs/ufs.h"

#define TYPE_MSOC_UFS "msoc-ufs"
OBJECT_DECLARE_SIMPLE_TYPE(MsocUfsState, MSOC_UFS)

/* addresses of the Exynos 2600 (D_TZPC_UFS: see msoc_ufs.c) */
#define MSOC_BLK_UFS_BASE       0x38000000
#define MSOC_BLK_UFS_SIZE       0x00200000
#define MSOC_UFS_TZPC_BASE      0x38010000
#define MSOC_UFS_SYSREG_BASE    0x38020000
#define MSOC_UFS_KW_BASE        0x38021000  /* second page of SYSREG_UFS */
#define MSOC_UFS_HCI_BASE       0x38100000
#define MSOC_UFS_HCI_VS_OFFSET  0x1000      /* the vendor registers start here */
#define MSOC_UFS_PHY_BASE       0x38104000
#define MSOC_UFS_SQD_BASE       0x38140000
#define MSOC_UFS_UNIPRO_BASE    0x38180000
#define MSOC_UFS_CPORT_BASE     0x381A0000
#define MSOC_UFS_FMP_BASE       0x381B0000
#define MSOC_UFS_PCS_BASE       0x381D0000
#define MSOC_UFS_REGS_SIZE      0x000E0000  /* from HCI to the end of PCS */

#define MSOC_SPI_UFS_EMBD       829
#define MSOC_SPI_UFS_EMBD_MCQ0  830
#define MSOC_UFS_NUM_MCQ_IRQ    10

/*
 * D_TZPC_UFS, DECPROT0 bit 0: who the UFS controller belongs to. 0 = secure (out of reset):
 * its DMA has the secure attribute and only secure accesses reach its registers. 1 =
 * non-secure: its DMA is non-secure, everyone may use the registers. Firmware that hands the
 * controller to the normal world sets the bit.
 */
#define MSOC_TZPC_UFS_EMBD_MASTER   (1U << 0)

/*
 * FMP: where the keys come from. Only secure software writes the register; EL3_Monitor does,
 * when the driver asks for a mode (SMC_CMD_FMP, whose values these are). A change empties the
 * key slots.
 *   KW_WRAPPED  software writes a wrapped key to FMP (SECUREKEY, TAG), FMP unwraps it with the
 *               wrapping key into the slot of the controller. x-CRYPTOCFG takes no key, it
 *               only turns the slot on
 *   KW_RAW      software writes the key to x-CRYPTOCFG
 */
#define MSOC_UFS_FMP_KWMODE         0xA000
#define MSOC_UFS_FMP_KW_WRAPPED     0       /* out of reset */
#define MSOC_UFS_FMP_KW_RAW         1

/*
 * The wrapping key of FMP, a page of its own for the secure software that makes the key (the
 * FMP trusted app). Key and IV can be written, not read; a write to them clears KW_VALID.
 * Non-secure accesses read 0 and write nothing. A reset of the controller leaves the page
 * alone. The kernel source names it only ("FMP_KW_SYSREG"): address and layout are this
 * model's.
 */
#define MSOC_UFS_KW_PBK0            0x00    /* 8 words */
#define MSOC_UFS_KW_IV0             0x20    /* 3 words */
#define MSOC_UFS_KW_VALID           0x30    /* bit 0 */

#define MSOC_FMP_PBK_BYTES          32
#define MSOC_FMP_IV_BYTES           12
#define MSOC_FMP_TAG_BYTES          16

struct MsocUfsState {
    SysBusDevice parent_obj;

    UfsHc ufs;                      /* the standard controller and the device */
    MemoryRegion *secure_memory;    /* what a secure controller sees; NULL = never secure */
    AddressSpace secure_as;
    bool no_secure_world;           /* the machine has no EL3: secure=off */

    MemoryRegion iomem;             /* all of BLK_UFS */
    MemoryRegion regs;              /* the controller's own registers, from HCI to PCS */
    AddressSpace regs_as;
    MemoryRegion gate;              /* in front of them while the controller is secure */
    MemoryRegion tzpc_mr, sysreg_mr, kw_mr, hci_mr, cryptocfg_mr, pma_mr, unipro_mr, cport_mr;
    MemoryRegion fmp_mr, pcs_mr;
    bool hibernated;                /* the link */
    uint32_t decprot0;
    uint32_t sysreg[0x1000 / 4];
    uint8_t kw_pbk[MSOC_FMP_PBK_BYTES], kw_iv[MSOC_FMP_IV_BYTES];
    bool kw_valid;
    uint32_t hci[0x2000 / 4];       /* vendor registers, from MSOC_UFS_HCI_VS_OFFSET */
    uint32_t pma[0x4000 / 4];
    uint32_t unipro[0x8000 / 4];
    uint32_t peer_unipro[0x8000 / 4];   /* attributes of the device, at the same offsets */
    uint32_t cport[0x9000 / 4];
    uint32_t fmp[0xb000 / 4];
    uint32_t pcs[0xa000 / 4];
};

/* msoc_fmp_siv.c */
bool msoc_fmp_siv_open(const uint8_t *key, const uint8_t *nonce, uint8_t *data, size_t len,
                       const uint8_t *tag);

#endif
