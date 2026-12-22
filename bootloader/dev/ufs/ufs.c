/*
 * UFS host controller driver for the bootloader: Exynos UFS, UFSHCI 3.x with one doorbell.
 *
 * What a bootloader needs and no more: one command at a time, the completion is polled, no
 * interrupt. The order of the bring-up is the one of the Exynos LK (dev/scsi/ufs.c): reset of
 * host and device, link start-up, NOP, fDeviceInit, power mode change, logical units. The
 * kernel's driver starts again from the reset, so nothing has to be handed over to it.
 *
 * The M-PHY calibration (CAL) that belongs around the link start-up on silicon is left out:
 * the PHY of the msoc machine is digital only.
 *
 * Every logical unit has blocks of 4096 bytes, and LK's threads have stacks of that size:
 * the block layer's own byte access, which keeps a block on the stack, cannot be used.
 * ufs_bio_read() and ufs_bio_write() take its place.
 */
#include <dev/ufs.h>

#include <arch/ops.h>
#include <kernel/mutex.h>
#include <kernel/vm.h>
#include <lib/bio.h>
#include <lk/err.h>
#include <lk/reg.h>
#include <lk/trace.h>
#include <platform.h>
#include <platform/time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LOCAL_TRACE 0

/* UFSHCI registers */
#define REG_IS              0x20
#define   IS_UTRCS          (1U << 0)
#define   IS_UPMS           (1U << 4)
#define   IS_UCCS           (1U << 10)
#define   IS_FATAL          ((1U << 11) | (1U << 16) | (1U << 17))  /* DFES, HCFES, SBFES */
#define REG_IE              0x24
#define REG_HCS             0x30
#define   HCS_DP            (1U << 0)
#define   HCS_UTRLRDY       (1U << 1)
#define   HCS_UCRDY         (1U << 3)
#define   HCS_UPMCRS(v)     (((v) >> 8) & 7)
#define   UPMCRS_LOCAL      1
#define REG_HCE             0x34
#define REG_UTRLBA          0x50
#define REG_UTRLBAU         0x54
#define REG_UTRLDBR         0x58
#define REG_UTRLRSR         0x60
#define REG_UICCMD          0x90
#define REG_UCMDARG1        0x94
#define REG_UCMDARG2        0x98
#define REG_UCMDARG3        0x9c

/* vendor registers */
#define HCI_SW_RST          0x1150
#define   SW_RST_ALL        0x3
#define HCI_GPIO_OUT        0x1170      /* bit 0: RST_n of the device */

/* UIC commands and the PHY adapter attributes of the power mode change */
#define DME_GET             0x01
#define DME_SET             0x02
#define DME_LINKSTARTUP     0x16
#define PA_ACTIVETXDATALANES    0x1560
#define PA_CONNECTEDTXDATALANES 0x1561
#define PA_TXGEAR               0x1568
#define PA_TXTERMINATION        0x1569
#define PA_HSSERIES             0x156a
#define PA_PWRMODE              0x1571
#define PA_ACTIVERXDATALANES    0x1580
#define PA_CONNECTEDRXDATALANES 0x1581
#define PA_RXGEAR               0x1583
#define PA_RXTERMINATION        0x1584
#define PA_MAXRXHSGEAR          0x1587
#define PWRMODE_FAST        1
#define HS_SERIES_B         2

/* UTP transfer request descriptor */
struct utrd {
    uint32_t dw0;           /* 31:28 command type, 26:25 direction, 24 interrupt */
    uint32_t dw1;
    uint32_t ocs;
    uint32_t dw3;
    uint32_t ucdba, ucdbau;
    uint16_t rsp_len, rsp_off;      /* in 32-bit words */
    uint16_t prdt_len, prdt_off;    /* entries, 32-bit words */
};
#define UTRD_TYPE_UFS       (1U << 28)
#define UTRD_DIR_NONE       (0U << 25)
#define UTRD_DIR_WRITE      (1U << 25)
#define UTRD_DIR_READ       (2U << 25)
#define OCS_MASK            0xf
#define OCS_SUCCESS         0x0
#define OCS_INVALID         0xf

struct prdt {
    uint32_t addr, addru, reserved, size;       /* size: bytes - 1 */
};
#define PRDT_MAX_BYTES      (256 * 1024)
#define PRDT_ENTRIES        128
#define MAX_TRANSFER        (32 * 1024 * 1024)

/* UFS protocol information unit: 12 bytes of header, 20 specific to the transaction */
struct upiu {
    uint8_t type, flags, lun, tag;
    uint8_t set, function, response, status;
    uint8_t ehs, info;
    uint8_t seg_len[2];
    uint8_t specific[20];
    uint8_t data[96];
};
#define UPIU_NOP_OUT        0x00
#define UPIU_COMMAND        0x01
#define UPIU_QUERY_REQ      0x16
#define UPIU_FLAG_READ      0x40
#define UPIU_FLAG_WRITE     0x20
#define QUERY_FUNC_READ     0x01
#define QUERY_FUNC_WRITE    0x81
#define QUERY_READ_DESC     0x01
#define QUERY_READ_FLAG     0x05
#define QUERY_SET_FLAG      0x06
#define FLAG_DEVICE_INIT    0x01
#define DESC_UNIT           0x02

/* the command descriptor of the one slot in use */
struct ucd {
    struct upiu req;
    struct upiu rsp;
    struct prdt prdt[PRDT_ENTRIES];
} __ALIGNED(128);

#define SCSI_TEST_UNIT_READY    0x00
#define SCSI_READ10             0x28
#define SCSI_WRITE10            0x2a
#define SCSI_SYNC_CACHE10       0x35
#define SCSI_CHECK_CONDITION    0x02

#define UFS_MAX_LU          8
#define BLOCK_SIZE          4096
#define TIMEOUT_UIC         500         /* ms */
#define TIMEOUT_QUERY       1500
#define TIMEOUT_SCSI        10000

struct ufs_lu {
    bdev_t bdev;
    uint8_t lun;
    bool written;
};

static struct {
    vaddr_t base;           /* 0 while the controller is not in use */
    struct utrd *utrl;
    struct ucd *ucd;
    uint8_t *bounce;        /* one block */
    mutex_t lock;
    struct ufs_lu *lu[UFS_MAX_LU];
} ufs;

static uint32_t rd(uint32_t offset) {
    return *REG32(ufs.base + offset);
}

static void wr(uint32_t offset, uint32_t value) {
    *REG32(ufs.base + offset) = value;
}

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = v >> 24;
    p[1] = v >> 16;
    p[2] = v >> 8;
    p[3] = v;
}

/* Wait until (register & mask) == value. */
static status_t wait_reg(uint32_t offset, uint32_t mask, uint32_t value, lk_time_t timeout) {
    const lk_time_t start = current_time();

    while ((rd(offset) & mask) != value) {
        if (current_time() - start > timeout) {
            return ERR_TIMED_OUT;
        }
    }
    return NO_ERROR;
}

static status_t uic_command(uint32_t cmd, uint32_t attr, uint32_t *value) {
    wr(REG_IS, IS_UCCS | IS_UPMS);
    wr(REG_UCMDARG1, attr << 16);
    wr(REG_UCMDARG2, 0);
    wr(REG_UCMDARG3, value ? *value : 0);
    wr(REG_UICCMD, cmd);

    status_t err = wait_reg(REG_IS, IS_UCCS, IS_UCCS, TIMEOUT_UIC);
    if (err) {
        return err;
    }
    if (rd(REG_UCMDARG2) & 0xff) {
        return ERR_IO;
    }
    if (value) {
        *value = rd(REG_UCMDARG3);
    }
    return NO_ERROR;
}

static uint32_t dme_get(uint32_t attr) {
    uint32_t value = 0;

    return uic_command(DME_GET, attr, &value) ? 0 : value;
}

static status_t dme_set(uint32_t attr, uint32_t value) {
    return uic_command(DME_SET, attr, &value);
}

/* Describe a buffer that is contiguous in virtual memory. Returns the number of entries. */
static int fill_prdt(struct prdt *prdt, const void *buf, size_t len) {
    vaddr_t va = (vaddr_t)buf;
    int n = 0;

    while (len) {
        const paddr_t pa = vaddr_to_paddr((void *)va);
        size_t chunk;

        if (!pa) {
            return ERR_INVALID_ARGS;
        }
        if ((vaddr_t)paddr_to_kvaddr(pa) == va) {
            chunk = PRDT_MAX_BYTES;         /* the kernel's own map: contiguous */
        } else {
            chunk = PAGE_SIZE - (va & (PAGE_SIZE - 1));
        }
        chunk = MIN(chunk, len);

        /* pages that follow each other in physical memory share an entry */
        if (n) {
            struct prdt *last = &prdt[n - 1];
            const uint64_t end = (((uint64_t)last->addru << 32) | last->addr) + last->size + 1;

            if (end == pa && last->size + 1 + chunk <= PRDT_MAX_BYTES) {
                last->size += chunk;
                va += chunk;
                len -= chunk;
                continue;
            }
        }
        if (n == PRDT_ENTRIES) {
            return ERR_TOO_BIG;
        }
        prdt[n].addr = (uint32_t)pa;
        prdt[n].addru = pa >> 32;
        prdt[n].reserved = 0;
        prdt[n].size = chunk - 1;
        n++;
        va += chunk;
        len -= chunk;
    }
    return n;
}

/* Send the request in ucd->req and wait for the response. */
static status_t send_request(uint32_t dir, int prdt_entries, lk_time_t timeout) {
    const paddr_t ucd_pa = vaddr_to_paddr(ufs.ucd);
    volatile struct utrd *d = ufs.utrl;
    const lk_time_t start = current_time();

    memset(&ufs.ucd->rsp, 0, sizeof(ufs.ucd->rsp));
    d->dw0 = UTRD_TYPE_UFS | dir;
    d->dw1 = 0;
    d->ocs = OCS_INVALID;
    d->dw3 = 0;
    d->ucdba = (uint32_t)ucd_pa;
    d->ucdbau = ucd_pa >> 32;
    d->rsp_len = sizeof(struct upiu) / 4;
    d->rsp_off = offsetof(struct ucd, rsp) / 4;
    d->prdt_len = prdt_entries;
    d->prdt_off = offsetof(struct ucd, prdt) / 4;

    DSB;    /* the descriptors before the doorbell; the controller's DMA is I/O coherent */
    wr(REG_IS, IS_UTRCS);
    wr(REG_UTRLDBR, 1);

    /* the controller writes the status before it clears the doorbell bit: look in memory
     * first, not at a register */
    while ((d->ocs & OCS_MASK) == OCS_INVALID) {
        if (current_time() - start > timeout) {
            printf("ufs: no answer: IS 0x%x HCS 0x%x doorbell 0x%x\n", rd(REG_IS), rd(REG_HCS),
                   rd(REG_UTRLDBR));
            return ERR_TIMED_OUT;
        }
        arch_spinloop_pause();
    }
    status_t err = wait_reg(REG_UTRLDBR, 1, 0, timeout);
    if (err) {
        return err;
    }
    DSB;
    if ((d->ocs & OCS_MASK) != OCS_SUCCESS) {
        printf("ufs: request type 0x%x failed: OCS %u\n", ufs.ucd->req.type, d->ocs & OCS_MASK);
        return ERR_IO;
    }
    return NO_ERROR;
}

static struct upiu *new_request(uint8_t type) {
    struct upiu *req = &ufs.ucd->req;

    memset(req, 0, sizeof(*req));
    req->type = type;
    return req;
}

static status_t ufs_query(uint8_t function, uint8_t opcode, uint8_t idn, uint8_t index,
                          uint16_t length) {
    struct upiu *req = new_request(UPIU_QUERY_REQ);

    req->function = function;
    req->specific[0] = opcode;
    req->specific[1] = idn;
    req->specific[2] = index;
    req->specific[6] = length >> 8;
    req->specific[7] = length;

    status_t err = send_request(UTRD_DIR_NONE, 0, TIMEOUT_QUERY);
    return err ? err : ufs.ucd->rsp.response ? ERR_IO : NO_ERROR;
}

/* One SCSI command. The first one after a reset ends with a unit attention: try again. */
static status_t scsi_command(uint8_t lun, const uint8_t cdb[10], uint32_t dir, const void *buf,
                             size_t len) {
    status_t err = ERR_IO;

    for (int i = 0; i < 3; i++) {
        struct upiu *req = new_request(UPIU_COMMAND);
        const int entries = fill_prdt(ufs.ucd->prdt, buf, len);

        if (entries < 0) {
            return entries;
        }
        req->flags = dir == UTRD_DIR_READ ? UPIU_FLAG_READ
                   : dir == UTRD_DIR_WRITE ? UPIU_FLAG_WRITE : 0;
        req->lun = lun;
        put_be32(&req->specific[0], len);
        memcpy(&req->specific[4], cdb, 10);

        err = send_request(dir, entries, TIMEOUT_SCSI);
        if (err) {
            return err;
        }
        if (!ufs.ucd->rsp.response && !ufs.ucd->rsp.status) {
            return NO_ERROR;
        }
        err = ERR_IO;
        if (ufs.ucd->rsp.status != SCSI_CHECK_CONDITION) {
            break;
        }
    }
    printf("ufs: unit %u: command 0x%02x failed: response %u status 0x%x\n", lun, cdb[0],
           ufs.ucd->rsp.response, ufs.ucd->rsp.status);
    return err;
}

/* block access */

static ssize_t ufs_transfer(bdev_t *dev, void *buf, bnum_t block, uint count, bool write) {
    struct ufs_lu *lu = containerof(dev, struct ufs_lu, bdev);
    uint done = 0;
    status_t err = NO_ERROR;

    mutex_acquire(&ufs.lock);
    if (!ufs.base) {
        err = ERR_NOT_READY;
    }
    while (!err && done < count) {
        const uint n = MIN(count - done, MAX_TRANSFER / BLOCK_SIZE);
        uint8_t cdb[10] = { write ? SCSI_WRITE10 : SCSI_READ10 };

        put_be32(&cdb[2], block + done);
        cdb[7] = n >> 8;
        cdb[8] = n;
        err = scsi_command(lu->lun, cdb, write ? UTRD_DIR_WRITE : UTRD_DIR_READ,
                           (uint8_t *)buf + (size_t)done * BLOCK_SIZE, (size_t)n * BLOCK_SIZE);
        done += n;
    }
    lu->written |= write;
    mutex_release(&ufs.lock);
    return err ? err : (ssize_t)((size_t)count * BLOCK_SIZE);
}

static ssize_t ufs_bio_read_block(bdev_t *dev, void *buf, bnum_t block, uint count) {
    return ufs_transfer(dev, buf, block, count, false);
}

static ssize_t ufs_bio_write_block(bdev_t *dev, const void *buf, bnum_t block, uint count) {
    return ufs_transfer(dev, (void *)buf, block, count, true);
}

/* Any range of bytes. Parts of a block, and buffers the PRDT cannot describe, go through
 * the bounce block. */
static ssize_t ufs_bytes(bdev_t *dev, uint8_t *buf, off_t offset, size_t len, bool write) {
    static mutex_t bounce_lock = MUTEX_INITIAL_VALUE(bounce_lock);
    size_t left = len;
    ssize_t ret = 0;

    mutex_acquire(&bounce_lock);
    while (left) {
        const bnum_t block = (uint64_t)offset / BLOCK_SIZE;
        const size_t in_block = (uint64_t)offset % BLOCK_SIZE;
        size_t n;

        if (!in_block && left >= BLOCK_SIZE && IS_ALIGNED((vaddr_t)buf, 4)) {
            n = ROUNDDOWN(left, BLOCK_SIZE);
            ret = ufs_transfer(dev, buf, block, n / BLOCK_SIZE, write);
        } else {
            n = MIN(BLOCK_SIZE - in_block, left);
            if (!write || n < BLOCK_SIZE) {
                ret = ufs_transfer(dev, ufs.bounce, block, 1, false);
            }
            if (ret >= 0 && write) {
                memcpy(ufs.bounce + in_block, buf, n);
                ret = ufs_transfer(dev, ufs.bounce, block, 1, true);
            } else if (ret >= 0) {
                memcpy(buf, ufs.bounce + in_block, n);
            }
        }
        if (ret < 0) {
            break;
        }
        buf += n;
        offset += n;
        left -= n;
    }
    mutex_release(&bounce_lock);
    return ret < 0 ? ret : (ssize_t)len;
}

static ssize_t ufs_bio_read(bdev_t *dev, void *buf, off_t offset, size_t len) {
    return ufs_bytes(dev, buf, offset, len, false);
}

static ssize_t ufs_bio_write(bdev_t *dev, const void *buf, off_t offset, size_t len) {
    return ufs_bytes(dev, (uint8_t *)buf, offset, len, true);
}

/* bring-up */

static status_t ufs_link_up(void) {
    status_t err;

    wr(HCI_SW_RST, SW_RST_ALL);
    err = wait_reg(HCI_SW_RST, SW_RST_ALL, 0, TIMEOUT_UIC);
    if (err) {
        return err;
    }
    wr(HCI_GPIO_OUT, 0);
    spin(5);
    wr(HCI_GPIO_OUT, 1);

    wr(REG_HCE, 1);
    if ((err = wait_reg(REG_HCE, 1, 1, TIMEOUT_UIC)) != NO_ERROR ||
        (err = wait_reg(REG_HCS, HCS_UCRDY, HCS_UCRDY, TIMEOUT_UIC)) != NO_ERROR ||
        (err = uic_command(DME_LINKSTARTUP, 0, NULL)) != NO_ERROR ||
        (err = wait_reg(REG_HCS, HCS_DP | HCS_UTRLRDY, HCS_DP | HCS_UTRLRDY,
                        TIMEOUT_UIC)) != NO_ERROR) {
        return err;
    }

    const paddr_t list = vaddr_to_paddr(ufs.utrl);
    wr(REG_IE, 0);
    wr(REG_UTRLBA, (uint32_t)list);
    wr(REG_UTRLBAU, list >> 32);
    wr(REG_UTRLRSR, 1);
    return NO_ERROR;
}

static status_t ufs_device_init(void) {
    const lk_time_t start = current_time();
    status_t err;

    new_request(UPIU_NOP_OUT);
    if ((err = send_request(UTRD_DIR_NONE, 0, TIMEOUT_QUERY)) != NO_ERROR ||
        (err = ufs_query(QUERY_FUNC_WRITE, QUERY_SET_FLAG, FLAG_DEVICE_INIT, 0, 0)) != NO_ERROR) {
        return err;
    }
    /* the device clears the flag when it is ready */
    do {
        err = ufs_query(QUERY_FUNC_READ, QUERY_READ_FLAG, FLAG_DEVICE_INIT, 0, 0);
        if (err) {
            return err;
        }
        if (!(ufs.ucd->rsp.specific[11] & 1)) {
            return NO_ERROR;
        }
    } while (current_time() - start < TIMEOUT_QUERY);
    return ERR_TIMED_OUT;
}

/* All connected lanes, the highest gear both sides have, series B. */
static status_t ufs_power_mode(void) {
    const uint32_t tx = dme_get(PA_CONNECTEDTXDATALANES);
    const uint32_t rx = dme_get(PA_CONNECTEDRXDATALANES);
    const uint32_t gear = dme_get(PA_MAXRXHSGEAR);
    const struct { uint32_t attr, value; } set[] = {
        { PA_ACTIVETXDATALANES, tx }, { PA_TXGEAR, gear }, { PA_TXTERMINATION, 1 },
        { PA_ACTIVERXDATALANES, rx }, { PA_RXGEAR, gear }, { PA_RXTERMINATION, 1 },
        { PA_HSSERIES, HS_SERIES_B },
        { PA_PWRMODE, PWRMODE_FAST << 4 | PWRMODE_FAST },
    };
    status_t err;

    if (!tx || !rx || !gear) {
        return ERR_IO;
    }
    for (size_t i = 0; i < countof(set); i++) {
        err = dme_set(set[i].attr, set[i].value);
        if (err) {
            return err;
        }
    }
    err = wait_reg(REG_IS, IS_UPMS, IS_UPMS, TIMEOUT_UIC);
    if (err || HCS_UPMCRS(rd(REG_HCS)) != UPMCRS_LOCAL) {
        return err ? err : ERR_IO;
    }
    printf("ufs: HS gear %u, %u lanes\n", gear, rx);
    return NO_ERROR;
}

static void ufs_find_units(void) {
    static const uint8_t ready[10] = { SCSI_TEST_UNIT_READY };

    for (uint8_t lun = 0; lun < UFS_MAX_LU; lun++) {
        const uint8_t *desc = ufs.ucd->rsp.data;
        char name[8];

        /* unit descriptor: 3 = bLUEnable, 4 = bBootLunID, 10 = bLogicalBlockSize (a power
         * of 2), 11..18 = qLogicalBlockCount */
        if (ufs_query(QUERY_FUNC_READ, QUERY_READ_DESC, DESC_UNIT, lun, 45) || !desc[3] ||
            desc[4]) {
            continue;
        }
        const uint64_t blocks = ((uint64_t)be32(desc + 11) << 32) | be32(desc + 15);
        if (desc[10] != 12 || blocks > UINT32_MAX) {
            printf("ufs: unit %u: 2^%u bytes per block, %llu blocks: not usable\n", lun,
                   desc[10], (unsigned long long)blocks);
            continue;
        }
        struct ufs_lu *lu = calloc(1, sizeof(*lu));
        if (!lu || scsi_command(lun, ready, UTRD_DIR_NONE, NULL, 0)) {
            free(lu);
            continue;
        }
        lu->lun = lun;
        ufs.lu[lun] = lu;
        snprintf(name, sizeof(name), "ufs%u", lun);
        bio_initialize_bdev(&lu->bdev, name, BLOCK_SIZE, blocks, 0, NULL, BIO_FLAGS_NONE);
        lu->bdev.read = ufs_bio_read;
        lu->bdev.write = ufs_bio_write;
        lu->bdev.read_block = ufs_bio_read_block;
        lu->bdev.write_block = ufs_bio_write_block;
        bio_register_device(&lu->bdev);
        printf("ufs: unit %u: %llu MiB\n", lun, (unsigned long long)blocks * BLOCK_SIZE >> 20);
    }
}

status_t ufs_init(vaddr_t base) {
    status_t err;
    const char *step = "memory";

    mutex_init(&ufs.lock);
    ufs.utrl = memalign(1024, sizeof(struct utrd) * 32);
    ufs.ucd = memalign(128, sizeof(struct ucd));
    ufs.bounce = memalign(BLOCK_SIZE, BLOCK_SIZE);
    if (!ufs.utrl || !ufs.ucd || !ufs.bounce) {
        err = ERR_NO_MEMORY;
        goto out;
    }
    memset(ufs.utrl, 0, sizeof(struct utrd) * 32);
    ufs.base = base;

    step = "link";
    if ((err = ufs_link_up()) != NO_ERROR) {
        goto out;
    }
    step = "device";
    if ((err = ufs_device_init()) != NO_ERROR) {
        goto out;
    }
    step = "power mode";
    if ((err = ufs_power_mode()) != NO_ERROR) {
        goto out;
    }
    ufs_find_units();
    return NO_ERROR;

out:
    printf("ufs: %s: failed (%d)\n", step, err);
    ufs.base = 0;
    return err;
}

void ufs_stop(void) {
    static const uint8_t sync[10] = { SCSI_SYNC_CACHE10 };

    if (!ufs.base) {
        return;
    }
    for (int i = 0; i < UFS_MAX_LU; i++) {
        if (ufs.lu[i] && ufs.lu[i]->written) {
            scsi_command(i, sync, UTRD_DIR_NONE, NULL, 0);
        }
    }
    wr(REG_HCE, 0);
    wait_reg(REG_HCE, 1, 0, TIMEOUT_UIC);
    ufs.base = 0;
}
