/*
 * msoc-ufs: BLK_UFS of the msoc machine, the UFS host controller of an Exynos 2600.
 *
 * The standard part of the controller and the UFS device behind it are QEMU's (hw/ufs). This
 * file is what the SoC puts around them:
 *
 *   0x38010000  D_TZPC_UFS   the TrustZone attribute of the controller's DMA
 *   0x38020000  SYSREG_UFS   I/O coherency setting, only stored
 *   0x38021000               wrapping key of FMP, for secure software only
 *   0x38100000  HCI          0x000..0x0fff standard registers (hw/ufs), 0x1000..0x2fff vendor
 *   0x38104000  M-PHY PMA    stored, except the calibration done bits
 *   0x38180000  UniPro       the attributes of the DME commands as registers
 *   0x381a0000  CPORT        log memory, stored
 *   0x381b0000  FMP          UFS protector: takes wrapped keys and unwraps them into the key
 *                            slots; key mode, self-test status. The encryption is that of the
 *                            standard controller (hw/ufs/crypto.c)
 *   0x381d0000  M-PHY PCS    stored
 *
 * Sources: the device tree (s5e9965-ufs.dtsi) and the UFS driver of the Galaxy S26 kernel
 * source for the addresses and for every register that has an effect here. D_TZPC_UFS is not
 * in that source: its address follows the order of the blocks in other Exynos SoCs (CMU,
 * D_TZPC, SYSREG, 0x10000 apart), and the meaning of its bit is this model's: while the
 * controller's DMA is secure, its registers can only be reached by secure software. The key
 * mode of FMP is a register of the monitor's, which the source knows by name only ("Kwmode");
 * its offset is this model's. So are the registers of the wrapping key and the algorithm, of
 * which the source shows the sizes: a key of 64 bytes and a tag of 16 for each slot, no nonce.
 * The model uses AES-256-GCM-SIV, which allows one IV for all keys of a boot. The number of
 * key slots is not in the source either: 32 is what the key status register has room for.
 *
 * The link is digital only: it always comes up with two lanes and high speed gear 5. What
 * drivers write to the PHY has no effect.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "hw/arm/msoc_ufs.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "system/address-spaces.h"

/* D_TZPC: one bit per protected thing, 0 = secure, 1 = non-secure */
#define TZPC_DECPROT0STAT       0x200
#define TZPC_DECPROT0SET        0x204
#define TZPC_DECPROT0CLR        0x208

/* vendor registers of the HCI, offsets from 0x38100000 */
#define HCI_SW_RST              0x1150
#define HCI_SW_RST_MASK         0x3         /* UniPro and link */
#define HCI_GPIO_OUT            0x1170      /* bit 0: RST_n of the device */
#define HCI_VS_IS_FIRST         0x1360      /* write 1 to clear, no source here */
#define HCI_VS_IS_LAST          0x1380
#define HCI_AH8_STATE           0x160c
#define HCI_AH8_STATE_IDLE      (1U << 0)
#define HCI_AH8_STATE_HIBERN8   (1U << 8)

/* M-PHY PMA: calibration done, one register per lane */
#define PMA_LANE_SIZE           0x1000
#define PMA_CAL_DONE            0x1f5c
#define PMA_CAL_DONE_BIT        (1U << 0)

/* FMP */
#define FMP_SELFTEST            0x0080
#define FMP_SELFTESTSTAT0       0x0084
#define FMP_SELFTESTSTAT1       0x0088
#define FMP_SELFTEST_DONE       (1U << 0)
#define FMP_KW_SECUREKEY        0x8000      /* wrapped key of a slot, 16 words, write only */
#define FMP_KW_TAG              0x8040      /* and its tag, 4 words */
#define FMP_KW_SLOT_SIZE        0x80
#define FMP_KW_SLOTS_END        (FMP_KW_SECUREKEY + UFS_CRYPTO_MAX_SLOTS * FMP_KW_SLOT_SIZE)
#define FMP_KW_CONTROL          0xa008      /* write: unwrap the keys of these slots */
#define FMP_KW_KEYVALID         0xa00c      /* one bit per key slot */
#define FMP_KW_TAGABORT         0xa010      /* the same, write 1 to clear: wrong tag */
#define FMP_KW_PBKABORT         0xa014      /* bit 0, write 1 to clear: no wrapping key */

/* UniPro attributes of the PHY adapter layer (MIPI UniPro 1.8 / 2.0) */
#define PA_AVAILTXDATALANES     0x1520
#define PA_AVAILRXDATALANES     0x1540
#define PA_ACTIVETXDATALANES    0x1560
#define PA_CONNECTEDTXDATALANES 0x1561
#define PA_TXGEAR               0x1568
#define PA_PWRMODE              0x1571
#define PA_ACTIVERXDATALANES    0x1580
#define PA_CONNECTEDRXDATALANES 0x1581
#define PA_RXGEAR               0x1583
#define PA_MAXRXPWMGEAR         0x1586
#define PA_MAXRXHSGEAR          0x1587
#define PA_HIBERN8TIME          0x15a7
#define PA_TACTIVATE            0x15a8
#define PA_GRANULARITY          0x15aa

#define MSOC_UFS_LANES          2
#define MSOC_UFS_HS_GEAR        5
#define PA_SLOWAUTO_MODE        5
#define PA_GRANULARITY_100US    6

/*
 * Register offset of a UniPro attribute: a layer takes 4 KiB, an attribute 4 bytes. Returns
 * -1 for an attribute that is not in the UniPro registers (M-PHY attributes, DME).
 */
static int unipro_attr_offset(uint32_t attr)
{
    switch (attr >> 12) {
    case 0x1:       /* L1.5, from 0x1500 */
        return attr >= 0x1500 && attr < 0x1900 ? 0x3000 + (attr - 0x1500) * 4 : -1;
    case 0x2:       /* L2 */
    case 0x3:       /* L3 */
    case 0x4:       /* L4 */
        return (attr & 0xfff) < 0x400 ?
               0x4000 + ((attr >> 12) - 2) * 0x1000 + (attr & 0xfff) * 4 : -1;
    default:
        return -1;
    }
}

static uint32_t *unipro_attr(MsocUfsState *s, uint32_t attr, bool peer)
{
    int offset = unipro_attr_offset(attr);

    if (offset < 0) {
        return NULL;
    }
    return peer ? &s->peer_unipro[offset / 4] : &s->unipro[offset / 4];
}

static void unipro_reset(MsocUfsState *s)
{
    s->hibernated = false;
    memset(s->unipro, 0, sizeof(s->unipro));
    memset(s->peer_unipro, 0, sizeof(s->peer_unipro));

    for (int peer = 0; peer < 2; peer++) {
        *unipro_attr(s, PA_AVAILTXDATALANES, peer) = MSOC_UFS_LANES;
        *unipro_attr(s, PA_AVAILRXDATALANES, peer) = MSOC_UFS_LANES;
        *unipro_attr(s, PA_ACTIVETXDATALANES, peer) = 1;
        *unipro_attr(s, PA_ACTIVERXDATALANES, peer) = 1;
        *unipro_attr(s, PA_TXGEAR, peer) = 1;
        *unipro_attr(s, PA_RXGEAR, peer) = 1;
        *unipro_attr(s, PA_PWRMODE, peer) = PA_SLOWAUTO_MODE << 4 | PA_SLOWAUTO_MODE;
        *unipro_attr(s, PA_GRANULARITY, peer) = PA_GRANULARITY_100US;
        *unipro_attr(s, PA_TACTIVATE, peer) = 1;
        *unipro_attr(s, PA_HIBERN8TIME, peer) = 1;
    }
}

static uint32_t msoc_ufs_dme_get(UfsHc *u, uint32_t attr_sel, bool peer)
{
    MsocUfsState *s = container_of(u, MsocUfsState, ufs);
    uint32_t *attr = unipro_attr(s, attr_sel >> 16, peer);

    if (!attr) {
        qemu_log_mask(LOG_UNIMP, "msoc-ufs: DME get of attribute 0x%04x%s\n",
                      attr_sel >> 16, peer ? " of the device" : "");
        return 0;
    }
    return *attr;
}

static void msoc_ufs_dme_set(UfsHc *u, uint32_t attr_sel, uint32_t value, bool peer)
{
    MsocUfsState *s = container_of(u, MsocUfsState, ufs);
    uint32_t *attr = unipro_attr(s, attr_sel >> 16, peer);

    if (attr) {
        *attr = value;
    }
}

/* The two sides have found each other: lanes and the device's gear are known now. */
static bool msoc_ufs_link_startup(UfsHc *u)
{
    MsocUfsState *s = container_of(u, MsocUfsState, ufs);

    for (int peer = 0; peer < 2; peer++) {
        *unipro_attr(s, PA_CONNECTEDTXDATALANES, peer) = MSOC_UFS_LANES;
        *unipro_attr(s, PA_CONNECTEDRXDATALANES, peer) = MSOC_UFS_LANES;
        *unipro_attr(s, PA_MAXRXHSGEAR, peer) = MSOC_UFS_HS_GEAR;
        *unipro_attr(s, PA_MAXRXPWMGEAR, peer) = 1;
    }
    return true;
}

static void msoc_ufs_hibernate(UfsHc *u, bool enter)
{
    container_of(u, MsocUfsState, ufs)->hibernated = enter;
}

/* The controller has emptied its key slots: FMP forgets what they were filled from. */
static void msoc_ufs_crypto_reset(UfsHc *u)
{
    MsocUfsState *s = container_of(u, MsocUfsState, ufs);

    memset(&s->fmp[FMP_KW_SECUREKEY / 4], 0, FMP_KW_SLOTS_END - FMP_KW_SECUREKEY);
    s->fmp[FMP_KW_TAGABORT / 4] = 0;
    s->fmp[FMP_KW_PBKABORT / 4] = 0;
}

static const UfsHostOps msoc_ufs_host_ops = {
    .dme_get = msoc_ufs_dme_get,
    .dme_set = msoc_ufs_dme_set,
    .link_startup = msoc_ufs_link_startup,
    .hibernate = msoc_ufs_hibernate,
    .crypto_reset = msoc_ufs_crypto_reset,
};

/* D_TZPC_UFS */

/*
 * The TrustZone attribute of the controller as a bus master. The controller itself knows
 * nothing of TrustZone; the SoC adds the attribute to everything it sends out. This is the
 * one place that does it: dma_as is what all of hw/ufs reads and writes memory through.
 */
static void msoc_ufs_update_master(MsocUfsState *s)
{
    bool nonsecure = s->decprot0 & MSOC_TZPC_UFS_EMBD_MASTER;

    s->ufs.dma_as = nonsecure ? &address_space_memory : &s->secure_as;
    memory_region_set_enabled(&s->gate, !nonsecure);
}

/* In front of the registers of a secure controller: non-secure accesses end here. */
static MemTxResult msoc_ufs_gate_read(void *opaque, hwaddr offset, uint64_t *data,
                                      unsigned size, MemTxAttrs attrs)
{
    MsocUfsState *s = opaque;
    uint32_t value = 0;
    MemTxResult ret = MEMTX_OK;

    if (attrs.secure) {
        value = address_space_ldl_le(&s->regs_as, s->regs.addr + offset, attrs, &ret);
    } else {
        qemu_log_mask(LOG_GUEST_ERROR, "msoc-ufs: non-secure read at 0x%" HWADDR_PRIx
                      " while the controller is secure\n", MSOC_UFS_HCI_BASE + offset);
    }
    *data = value;
    return ret;
}

static MemTxResult msoc_ufs_gate_write(void *opaque, hwaddr offset, uint64_t value,
                                       unsigned size, MemTxAttrs attrs)
{
    MsocUfsState *s = opaque;
    MemTxResult ret = MEMTX_OK;

    if (attrs.secure) {
        address_space_stl_le(&s->regs_as, s->regs.addr + offset, value, attrs, &ret);
    } else {
        qemu_log_mask(LOG_GUEST_ERROR, "msoc-ufs: non-secure write at 0x%" HWADDR_PRIx
                      " while the controller is secure\n", MSOC_UFS_HCI_BASE + offset);
    }
    return ret;
}

static const MemoryRegionOps msoc_ufs_gate_ops = {
    .read_with_attrs = msoc_ufs_gate_read,
    .write_with_attrs = msoc_ufs_gate_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 8,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static MemTxResult msoc_ufs_tzpc_read(void *opaque, hwaddr offset, uint64_t *data,
                                      unsigned size, MemTxAttrs attrs)
{
    MsocUfsState *s = opaque;

    *data = 0;
    if (!attrs.secure) {
        qemu_log_mask(LOG_GUEST_ERROR, "msoc-ufs: non-secure read of D_TZPC_UFS\n");
        return MEMTX_OK;
    }
    if (offset == TZPC_DECPROT0STAT) {
        *data = s->decprot0;
    }
    return MEMTX_OK;
}

static MemTxResult msoc_ufs_tzpc_write(void *opaque, hwaddr offset, uint64_t value,
                                       unsigned size, MemTxAttrs attrs)
{
    MsocUfsState *s = opaque;

    if (!attrs.secure) {
        qemu_log_mask(LOG_GUEST_ERROR, "msoc-ufs: non-secure write to D_TZPC_UFS\n");
        return MEMTX_OK;
    }
    switch (offset) {
    case TZPC_DECPROT0SET:
        s->decprot0 |= value;
        break;
    case TZPC_DECPROT0CLR:
        s->decprot0 &= ~value;
        break;
    }
    msoc_ufs_update_master(s);
    return MEMTX_OK;
}

static const MemoryRegionOps msoc_ufs_tzpc_ops = {
    .read_with_attrs = msoc_ufs_tzpc_read,
    .write_with_attrs = msoc_ufs_tzpc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

/* HCI vendor registers: 0x1000..0x2fff of the HCI */

static void msoc_ufs_selftest(MsocUfsState *s)
{
    s->fmp[FMP_SELFTESTSTAT0 / 4] = FMP_SELFTEST_DONE;
    s->fmp[FMP_SELFTESTSTAT1 / 4] = 0;
}

static uint64_t msoc_ufs_hci_read(void *opaque, hwaddr offset, unsigned size)
{
    MsocUfsState *s = opaque;

    offset += MSOC_UFS_HCI_VS_OFFSET;
    switch (offset) {
    case HCI_AH8_STATE:
        return s->hibernated ? HCI_AH8_STATE_HIBERN8 : HCI_AH8_STATE_IDLE;
    default:
        return s->hci[(offset - MSOC_UFS_HCI_VS_OFFSET) / 4];
    }
}

static void msoc_ufs_hci_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    MsocUfsState *s = opaque;
    uint32_t *reg = &s->hci[offset / 4];

    offset += MSOC_UFS_HCI_VS_OFFSET;
    switch (offset) {
    case HCI_SW_RST:
        /* done at once: the bits read as zero */
        if (value & HCI_SW_RST_MASK) {
            ufs_host_reset(&s->ufs);
            unipro_reset(s);
            msoc_ufs_selftest(s);
        }
        break;
    case HCI_GPIO_OUT:
        if ((*reg & 1) && !(value & 1)) {
            ufs_device_reset(&s->ufs);
        }
        *reg = value;
        break;
    case HCI_VS_IS_FIRST ... HCI_VS_IS_LAST:
        if (offset % 0x10 == 0) {
            *reg &= ~value;
        } else {
            *reg = value;
        }
        break;
    default:
        *reg = value;
        break;
    }
}

static const MemoryRegionOps msoc_ufs_hci_ops = {
    .read = msoc_ufs_hci_read,
    .write = msoc_ufs_hci_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

/* FMP */

/* On a machine without a secure world everyone may do what only secure software may do. */
static bool msoc_ufs_is_secure(MsocUfsState *s, MemTxAttrs attrs)
{
    return attrs.secure || s->no_secure_world;
}

static uint64_t msoc_ufs_kw_read(MsocUfsState *s, hwaddr offset, MemTxAttrs attrs)
{
    return offset == MSOC_UFS_KW_VALID && msoc_ufs_is_secure(s, attrs) ? s->kw_valid : 0;
}

/* The value of a write is a secret: no message names it. */
static void msoc_ufs_kw_write(MsocUfsState *s, hwaddr offset, uint32_t value, MemTxAttrs attrs)
{
    if (!msoc_ufs_is_secure(s, attrs)) {
        qemu_log_mask(LOG_GUEST_ERROR, "msoc-ufs: non-secure write to the wrapping key, "
                      "offset 0x%x\n", (unsigned)offset);
        return;
    }
    switch (offset) {
    case MSOC_UFS_KW_PBK0 ... MSOC_UFS_KW_PBK0 + MSOC_FMP_PBK_BYTES - 4:
        stl_le_p(s->kw_pbk + offset - MSOC_UFS_KW_PBK0, value);
        s->kw_valid = false;
        break;
    case MSOC_UFS_KW_IV0 ... MSOC_UFS_KW_IV0 + MSOC_FMP_IV_BYTES - 4:
        stl_le_p(s->kw_iv + offset - MSOC_UFS_KW_IV0, value);
        s->kw_valid = false;
        break;
    case MSOC_UFS_KW_VALID:
        s->kw_valid = value & 1;
        break;
    }
}

static MemTxResult msoc_ufs_kw_mr_read(void *opaque, hwaddr offset, uint64_t *data,
                                       unsigned size, MemTxAttrs attrs)
{
    *data = msoc_ufs_kw_read(opaque, offset, attrs);
    return MEMTX_OK;
}

static MemTxResult msoc_ufs_kw_mr_write(void *opaque, hwaddr offset, uint64_t value,
                                        unsigned size, MemTxAttrs attrs)
{
    msoc_ufs_kw_write(opaque, offset, value, attrs);
    return MEMTX_OK;
}

static const MemoryRegionOps msoc_ufs_kw_ops = {
    .read_with_attrs = msoc_ufs_kw_mr_read,
    .write_with_attrs = msoc_ufs_kw_mr_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void msoc_ufs_fmp_set_mode(MsocUfsState *s, uint32_t mode)
{
    s->fmp[MSOC_UFS_FMP_KWMODE / 4] = mode;
    ufs_crypto_set_host_keys(&s->ufs, mode != MSOC_UFS_FMP_KW_RAW);
}

/*
 * Unwraps what software has written for a slot. The two halves of the key lie the other way
 * round in the registers: the driver swaps them ("Swap File key and Tweak key").
 */
static void msoc_ufs_fmp_unwrap(MsocUfsState *s, int slot)
{
    const uint32_t *regs = &s->fmp[(FMP_KW_SECUREKEY + slot * FMP_KW_SLOT_SIZE) / 4];
    const uint32_t *tag_regs = &s->fmp[(FMP_KW_TAG + slot * FMP_KW_SLOT_SIZE) / 4];
    uint8_t key[UFS_CRYPTO_KEY_BYTES], tag[MSOC_FMP_TAG_BYTES];
    int words = UFS_CRYPTO_KEY_BYTES / 4;

    if (!s->kw_valid) {
        s->fmp[FMP_KW_PBKABORT / 4] |= 1;
        return;
    }
    for (int i = 0; i < words; i++) {
        stl_le_p(key + i * 4, regs[(i + words / 2) % words]);
    }
    for (int i = 0; i < MSOC_FMP_TAG_BYTES / 4; i++) {
        stl_le_p(tag + i * 4, tag_regs[i]);
    }
    if (msoc_fmp_siv_open(s->kw_pbk, s->kw_iv, key, sizeof(key), tag)) {
        ufs_crypto_host_key(&s->ufs, slot, key);
    } else {
        s->fmp[FMP_KW_TAGABORT / 4] |= 1U << slot;
    }
    memset(key, 0, sizeof(key));
}

static MemTxResult msoc_ufs_fmp_read(void *opaque, hwaddr offset, uint64_t *data,
                                     unsigned size, MemTxAttrs attrs)
{
    MsocUfsState *s = opaque;

    switch (offset) {
    case FMP_KW_KEYVALID:
        *data = ufs_crypto_valid_slots(&s->ufs);
        break;
    case FMP_KW_SECUREKEY ... FMP_KW_SLOTS_END - 1:
        *data = 0;
        break;
    default:
        *data = s->fmp[offset / 4];
        break;
    }
    return MEMTX_OK;
}

static MemTxResult msoc_ufs_fmp_write(void *opaque, hwaddr offset, uint64_t value,
                                      unsigned size, MemTxAttrs attrs)
{
    MsocUfsState *s = opaque;

    switch (offset) {
    case MSOC_UFS_FMP_KWMODE:
        if (msoc_ufs_is_secure(s, attrs)) {
            msoc_ufs_fmp_set_mode(s, value);
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "msoc-ufs: non-secure write to the FMP key mode\n");
        }
        break;
    case FMP_KW_SECUREKEY ... FMP_KW_SLOTS_END - 1:
        /* what the slot was filled from changes: its key is gone */
        s->fmp[offset / 4] = value;
        ufs_crypto_host_key(&s->ufs, (offset - FMP_KW_SECUREKEY) / FMP_KW_SLOT_SIZE, NULL);
        break;
    case FMP_KW_CONTROL:
        if (s->fmp[MSOC_UFS_FMP_KWMODE / 4] != MSOC_UFS_FMP_KW_WRAPPED) {
            break;
        }
        for (int i = 0; i < s->ufs.params.crypto_slots; i++) {
            if (value & (1U << i)) {
                msoc_ufs_fmp_unwrap(s, i);
            }
        }
        break;
    case FMP_KW_TAGABORT:
    case FMP_KW_PBKABORT:
        s->fmp[offset / 4] &= ~value;
        break;
    case FMP_KW_KEYVALID:
        break;
    case FMP_SELFTEST:
        if (value & 1) {
            msoc_ufs_selftest(s);
        }
        break;
    case FMP_SELFTESTSTAT0:
        s->fmp[offset / 4] &= ~value;
        break;
    case FMP_SELFTESTSTAT1:
        break;
    default:
        s->fmp[offset / 4] = value;
        break;
    }
    return MEMTX_OK;
}

static const MemoryRegionOps msoc_ufs_fmp_ops = {
    .read_with_attrs = msoc_ufs_fmp_read,
    .write_with_attrs = msoc_ufs_fmp_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

/* Blocks whose registers only keep what is written to them */

static uint64_t msoc_ufs_store_read(void *opaque, hwaddr offset, unsigned size)
{
    uint32_t *regs = opaque;

    return regs[offset / 4];
}

static void msoc_ufs_store_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    uint32_t *regs = opaque;

    regs[offset / 4] = value;
}

static const MemoryRegionOps msoc_ufs_store_ops = {
    .read = msoc_ufs_store_read,
    .write = msoc_ufs_store_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t msoc_ufs_pma_read(void *opaque, hwaddr offset, unsigned size)
{
    uint32_t *regs = opaque;

    if (offset >= PMA_CAL_DONE && (offset - PMA_CAL_DONE) % PMA_LANE_SIZE == 0) {
        return regs[offset / 4] | PMA_CAL_DONE_BIT;
    }
    return regs[offset / 4];
}

static const MemoryRegionOps msoc_ufs_pma_ops = {
    .read = msoc_ufs_pma_read,
    .write = msoc_ufs_store_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

/* One block of the controller's registers. */
static void msoc_ufs_add(MsocUfsState *s, MemoryRegion *mr, const MemoryRegionOps *ops,
                         void *opaque, const char *name, hwaddr base, uint64_t size)
{
    memory_region_init_io(mr, OBJECT(s), ops, opaque, name, size);
    memory_region_add_subregion_overlap(&s->regs, base - MSOC_UFS_HCI_BASE, mr, 1);
}

static void msoc_ufs_realize(DeviceState *dev, Error **errp)
{
    MsocUfsState *s = MSOC_UFS(dev);

    /* the bus of the UFS device is "ufs-bus.0" */
    s->ufs.host_ops = &msoc_ufs_host_ops;
    if (!ufs_realize(&s->ufs, dev, &address_space_memory, errp)) {
        return;
    }
    address_space_init(&s->secure_as,
                       s->secure_memory ? s->secure_memory : get_system_memory(),
                       "msoc-ufs-secure");

    memory_region_init_io(&s->kw_mr, OBJECT(s), &msoc_ufs_kw_ops, s, "msoc-ufs.kw", 0x1000);
    memory_region_add_subregion(&s->iomem, MSOC_UFS_KW_BASE - MSOC_BLK_UFS_BASE, &s->kw_mr);
    memory_region_init_io(&s->tzpc_mr, OBJECT(s), &msoc_ufs_tzpc_ops, s, "msoc-ufs.tzpc",
                          0x1000);
    memory_region_add_subregion(&s->iomem, MSOC_UFS_TZPC_BASE - MSOC_BLK_UFS_BASE,
                                &s->tzpc_mr);
    memory_region_init_io(&s->sysreg_mr, OBJECT(s), &msoc_ufs_store_ops, s->sysreg,
                          "msoc-ufs.sysreg", sizeof(s->sysreg));
    memory_region_add_subregion(&s->iomem, MSOC_UFS_SYSREG_BASE - MSOC_BLK_UFS_BASE,
                                &s->sysreg_mr);

    memory_region_init(&s->regs, OBJECT(s), "msoc-ufs.regs", MSOC_UFS_REGS_SIZE);
    memory_region_add_subregion(&s->iomem, MSOC_UFS_HCI_BASE - MSOC_BLK_UFS_BASE, &s->regs);
    /* the root of an address space keeps its place in its container: regs.addr */
    address_space_init(&s->regs_as, &s->regs, "msoc-ufs-regs");
    memory_region_init_io(&s->gate, OBJECT(s), &msoc_ufs_gate_ops, s, "msoc-ufs.gate",
                          MSOC_UFS_REGS_SIZE);
    /* the gate passes the access on to another region of the same device */
    s->gate.disable_reentrancy_guard = true;
    memory_region_add_subregion_overlap(&s->iomem, MSOC_UFS_HCI_BASE - MSOC_BLK_UFS_BASE,
                                        &s->gate, 1);

    memory_region_add_subregion(&s->regs, 0, &s->ufs.iomem);
    msoc_ufs_add(s, &s->hci_mr, &msoc_ufs_hci_ops, s, "msoc-ufs.hci-vs",
                 MSOC_UFS_HCI_BASE + MSOC_UFS_HCI_VS_OFFSET, sizeof(s->hci));
    if (s->ufs.crypto) {
        /* the key slots: standard registers in the middle of the vendor's */
        memory_region_init_alias(&s->cryptocfg_mr, OBJECT(s), "msoc-ufs.cryptocfg",
                                 &s->ufs.crypto_iomem, 0,
                                 memory_region_size(&s->ufs.crypto_iomem));
        memory_region_add_subregion_overlap(&s->regs, UFS_CRYPTO_CFG_OFFSET,
                                            &s->cryptocfg_mr, 2);
    }
    msoc_ufs_add(s, &s->pma_mr, &msoc_ufs_pma_ops, s->pma, "msoc-ufs.pma",
                 MSOC_UFS_PHY_BASE, sizeof(s->pma));
    msoc_ufs_add(s, &s->unipro_mr, &msoc_ufs_store_ops, s->unipro, "msoc-ufs.unipro",
                 MSOC_UFS_UNIPRO_BASE, sizeof(s->unipro));
    msoc_ufs_add(s, &s->cport_mr, &msoc_ufs_store_ops, s->cport, "msoc-ufs.cport",
                 MSOC_UFS_CPORT_BASE, sizeof(s->cport));
    msoc_ufs_add(s, &s->fmp_mr, &msoc_ufs_fmp_ops, s, "msoc-ufs.fmp",
                 MSOC_UFS_FMP_BASE, sizeof(s->fmp));
    msoc_ufs_add(s, &s->pcs_mr, &msoc_ufs_store_ops, s->pcs, "msoc-ufs.pcs",
                 MSOC_UFS_PCS_BASE, sizeof(s->pcs));
    msoc_ufs_update_master(s);
}

/*
 * Out of reset the controller is secure: the boot ROM reads into secure memory. Without a
 * secure view of memory (secure=off, or a boot ROM that does not use it) it is non-secure.
 * On a machine without a secure world nobody could choose the key mode of FMP: it takes raw
 * keys from the start there.
 */
static void msoc_ufs_reset_hold(Object *obj, ResetType type)
{
    MsocUfsState *s = MSOC_UFS(obj);

    ufs_host_reset(&s->ufs);
    ufs_device_reset(&s->ufs);
    unipro_reset(s);
    memset(s->hci, 0, sizeof(s->hci));
    memset(s->pma, 0, sizeof(s->pma));
    memset(s->pcs, 0, sizeof(s->pcs));
    memset(s->cport, 0, sizeof(s->cport));
    memset(s->fmp, 0, sizeof(s->fmp));
    memset(s->sysreg, 0, sizeof(s->sysreg));
    memset(s->kw_pbk, 0, sizeof(s->kw_pbk));
    memset(s->kw_iv, 0, sizeof(s->kw_iv));
    s->kw_valid = false;
    msoc_ufs_selftest(s);
    msoc_ufs_fmp_set_mode(s, s->no_secure_world ? MSOC_UFS_FMP_KW_RAW : MSOC_UFS_FMP_KW_WRAPPED);
    s->decprot0 = s->secure_memory ? 0 : MSOC_TZPC_UFS_EMBD_MASTER;
    msoc_ufs_update_master(s);
}

static void msoc_ufs_init(Object *obj)
{
    MsocUfsState *s = MSOC_UFS(obj);

    memory_region_init(&s->iomem, obj, "msoc-ufs", MSOC_BLK_UFS_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->ufs.irq);
}

static const Property msoc_ufs_props[] = {
    DEFINE_PROP_LINK("secure-memory", MsocUfsState, secure_memory, TYPE_MEMORY_REGION,
                     MemoryRegion *),
    DEFINE_PROP_BOOL("no-secure-world", MsocUfsState, no_secure_world, false),
    DEFINE_PROP_STRING("serial", MsocUfsState, ufs.params.serial),
    DEFINE_PROP_UINT8("crypto-slots", MsocUfsState, ufs.params.crypto_slots, 32),
    DEFINE_PROP_UINT8("nutrs", MsocUfsState, ufs.params.nutrs, 32),
    DEFINE_PROP_UINT8("nutmrs", MsocUfsState, ufs.params.nutmrs, 8),
    DEFINE_PROP_BOOL("mcq", MsocUfsState, ufs.params.mcq, false),
    DEFINE_PROP_UINT8("mcq-maxq", MsocUfsState, ufs.params.mcq_maxq, 10),
    DEFINE_PROP_UINT32("wb-max-size", MsocUfsState, ufs.params.wb_max_size, 0x400),
    DEFINE_PROP_UINT32("wb-min-size", MsocUfsState, ufs.params.wb_min_size, 0x100),
    /* tests of the driver's error handling (docs of the ufs device in QEMU 11.2) */
    DEFINE_PROP_UNSIGNED("x-fault-inject-tag", MsocUfsState, ufs.params.fault_inject_tag,
                         UFS_FAULT_INJECT_TAG_NONE, ufs_prop_fault_inject_tag, uint32_t),
    DEFINE_PROP_SIGNED("x-fault-inject-mode", MsocUfsState, ufs.params.fault_inject_mode,
                       UFS_FAULT_INJECT_ABORT_SUCCESS, ufs_prop_fault_inject_mode,
                       UfsFaultInjectMode),
};

static const VMStateDescription msoc_ufs_vmstate = {
    .name = TYPE_MSOC_UFS,
    .unmigratable = 1,
};

static void msoc_ufs_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->realize = msoc_ufs_realize;
    dc->vmsd = &msoc_ufs_vmstate;
    dc->desc = "BLK_UFS of the msoc machine: UFS host controller with FMP";
    dc->user_creatable = false;
    device_class_set_props(dc, msoc_ufs_props);
    set_bit(DEVICE_CATEGORY_STORAGE, dc->categories);
    rc->phases.hold = msoc_ufs_reset_hold;
}

static const TypeInfo msoc_ufs_info = {
    .name = TYPE_MSOC_UFS,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(MsocUfsState),
    .instance_init = msoc_ufs_init,
    .class_init = msoc_ufs_class_init,
};

static void msoc_ufs_register_types(void)
{
    type_register_static(&msoc_ufs_info);
}

type_init(msoc_ufs_register_types)
