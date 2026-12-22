/*
 * UFS for the boot stages of the msoc machine: iROM and EPBL read their images from the boot
 * logical unit of the UFS device.
 *
 * The images are in the device's boot unit A or B; both hold the layout of msoc_boot0.h from
 * their first block on. The stages read the well-known unit "Boot" (0xB0), which shows the
 * one that the device's attribute bBootLunEn names.
 *
 * TF-A has a UFS driver (drivers/ufs/ufs.c). It is not used here: it reports errors by
 * assert() only, which a release build does not have, it expects units 0 to 7 to exist, and
 * it does not take over a link in a high gear. What the boot stages need is small: one
 * command at a time, the completion is polled.
 *
 * Out of reset the UFS controller belongs to the secure world: its DMA reaches the secure
 * internal RAM, and non-secure software (BL2 runs at non-secure EL1 in the middle of this)
 * cannot reach its registers. msoc_ufs_release() gives it to the normal world when EPBL has
 * read everything (machine/hw/arm/msoc_ufs.c in the project, D_TZPC_UFS).
 *
 * The controller's DMA is I/O coherent, as the Exynos 2600 sets it up (UFS_SHARABILITY in
 * SYSREG_UFS): no cache maintenance for descriptors and data. The M-PHY calibration that a
 * silicon boot ROM does around the link start-up has no counterpart here.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <errno.h>
#include <string.h>

#include <platform_def.h>

#include <arch_helpers.h>
#include <common/debug.h>
#include <lib/mmio.h>
#include <lib/utils_def.h>

#include <msoc_ufs.h>

/* UFSHCI */
#define REG(offset)		(MSOC_UFS_HCI_BASE + (offset))
#define REG_IS			REG(0x20)
#define   IS_UPMS		BIT_32(4)
#define   IS_UCCS		BIT_32(10)
#define   IS_UTRCS		BIT_32(0)
#define REG_IE			REG(0x24)
#define REG_HCS			REG(0x30)
#define   HCS_DP		BIT_32(0)
#define   HCS_UTRLRDY		BIT_32(1)
#define   HCS_UCRDY		BIT_32(3)
#define   HCS_UPMCRS_MASK	U(0x700)
#define   HCS_UPMCRS_LOCAL	U(0x100)
#define REG_HCE			REG(0x34)
#define REG_UTRLBA		REG(0x50)
#define REG_UTRLBAU		REG(0x54)
#define REG_UTRLDBR		REG(0x58)
#define REG_UTRLRSR		REG(0x60)
#define REG_UICCMD		REG(0x90)
#define REG_UCMDARG1		REG(0x94)
#define REG_UCMDARG2		REG(0x98)
#define REG_UCMDARG3		REG(0x9c)
/* vendor registers */
#define HCI_SW_RST		REG(0x1150)
#define   SW_RST_ALL		U(0x3)
#define HCI_GPIO_OUT		REG(0x1170)	/* bit 0: RST_n of the device */

#define DME_GET			U(0x01)
#define DME_SET			U(0x02)
#define DME_LINKSTARTUP		U(0x16)
#define PA_ACTIVETXDATALANES	U(0x1560)
#define PA_CONNECTEDTXDATALANES	U(0x1561)
#define PA_TXGEAR		U(0x1568)
#define PA_HSSERIES		U(0x156a)
#define PA_PWRMODE		U(0x1571)
#define PA_ACTIVERXDATALANES	U(0x1580)
#define PA_CONNECTEDRXDATALANES	U(0x1581)
#define PA_RXGEAR		U(0x1583)
#define PA_MAXRXHSGEAR		U(0x1587)
#define HS_SERIES_B		U(2)
#define PWRMODE_FAST_BOTH	U(0x11)

struct utrd {
	uint32_t dw0, dw1, ocs, dw3;
	uint32_t ucdba, ucdbau;
	uint16_t rsp_len, rsp_off;	/* 32-bit words */
	uint16_t prdt_len, prdt_off;	/* entries, 32-bit words */
};
#define UTRD_TYPE_UFS		BIT_32(28)
#define UTRD_DIR_READ		(U(2) << 25)
#define OCS_MASK		U(0xf)
#define OCS_INVALID		U(0xf)

struct prdt {
	uint32_t addr, addru, reserved, size;	/* size: bytes - 1 */
};
#define PRDT_MAX_BYTES		U(0x40000)
#define PRDT_ENTRIES		64U		/* 16 MiB, the whole unit */

struct upiu {
	uint8_t type, flags, lun, tag;
	uint8_t set, function, response, status;
	uint8_t ehs, info, seg_len[2];
	uint8_t specific[20];
	uint8_t data[32];
};
#define UPIU_NOP_OUT		U(0x00)
#define UPIU_COMMAND		U(0x01)
#define UPIU_QUERY_REQ		U(0x16)
#define UPIU_FLAG_READ		U(0x40)
#define QUERY_FUNC_READ		U(0x01)
#define QUERY_FUNC_WRITE	U(0x81)
#define QUERY_READ_ATTR		U(0x03)
#define QUERY_READ_FLAG		U(0x05)
#define QUERY_SET_FLAG		U(0x06)
#define FLAG_DEVICE_INIT	U(0x01)
#define ATTR_BOOT_LUN_EN	U(0x00)

#define WLUN_BOOT		U(0xb0)
#define SCSI_READ10		U(0x28)
#define SCSI_CHECK_CONDITION	U(0x02)

/* the request list needs a 1 KiB boundary, a command descriptor one of 128 bytes */
static struct utrd utrl[32] __aligned(1024);
static struct {
	struct upiu req, rsp;
	struct prdt prdt[PRDT_ENTRIES];
} ucd __aligned(128);

#define TIMEOUT_REG_MS		500U
#define TIMEOUT_CMD_MS		5000U

static uint64_t deadline(unsigned int ms)
{
	return read_cntpct_el0() + (read_cntfrq_el0() / 1000U) * ms;
}

static int wait_reg(uintptr_t reg, uint32_t mask, uint32_t value, unsigned int ms)
{
	const uint64_t end = deadline(ms);

	while ((mmio_read_32(reg) & mask) != value) {
		if (read_cntpct_el0() > end) {
			return -ETIMEDOUT;
		}
	}
	return 0;
}

static struct upiu *new_request(uint8_t type)
{
	memset(&ucd.req, 0, sizeof(ucd.req));
	ucd.req.type = type;
	return &ucd.req;
}

/* Send the request in ucd.req, wait for the response in ucd.rsp. */
static int send_request(uint32_t dir, unsigned int prdt_entries)
{
	volatile struct utrd *d = &utrl[0];
	const uint64_t end = deadline(TIMEOUT_CMD_MS);
	const uintptr_t desc = (uintptr_t)&ucd;

	memset(&ucd.rsp, 0, sizeof(ucd.rsp));
	d->dw0 = UTRD_TYPE_UFS | dir;
	d->dw1 = 0U;
	d->ocs = OCS_INVALID;
	d->dw3 = 0U;
	d->ucdba = (uint32_t)desc;
	d->ucdbau = (uint32_t)((uint64_t)desc >> 32);
	d->rsp_len = sizeof(ucd.rsp) / 4U;
	d->rsp_off = ((uintptr_t)&ucd.rsp - desc) / 4U;
	d->prdt_len = prdt_entries;
	d->prdt_off = ((uintptr_t)&ucd.prdt - desc) / 4U;
	dsb();
	mmio_write_32(REG_IS, IS_UTRCS);
	mmio_write_32(REG_UTRLDBR, 1U);

	/* the status is written to memory before the doorbell bit is cleared */
	while ((d->ocs & OCS_MASK) == OCS_INVALID) {
		if (read_cntpct_el0() > end) {
			return -ETIMEDOUT;
		}
	}
	if (wait_reg(REG_UTRLDBR, 1U, 0U, TIMEOUT_REG_MS) != 0) {
		return -ETIMEDOUT;
	}
	dsb();
	return ((d->ocs & OCS_MASK) == 0U) ? 0 : -EIO;
}

static int set_request_list(void)
{
	const uintptr_t list = (uintptr_t)utrl;

	/* the address may only change while the list is stopped and empty */
	mmio_write_32(REG_UTRLRSR, 0U);
	if (wait_reg(REG_UTRLDBR, UINT32_MAX, 0U, TIMEOUT_REG_MS) != 0) {
		return -EBUSY;
	}
	mmio_write_32(REG_IE, 0U);
	mmio_write_32(REG_UTRLBA, (uint32_t)list);
	mmio_write_32(REG_UTRLBAU, (uint32_t)((uint64_t)list >> 32));
	mmio_write_32(REG_UTRLRSR, 1U);
	return 0;
}

#if defined(IMAGE_BL1)
static int uic_command(uint32_t cmd, uint32_t attr, uint32_t *value)
{
	int err;

	mmio_write_32(REG_IS, IS_UCCS | IS_UPMS);
	mmio_write_32(REG_UCMDARG1, attr << 16);
	mmio_write_32(REG_UCMDARG2, 0U);
	mmio_write_32(REG_UCMDARG3, *value);
	mmio_write_32(REG_UICCMD, cmd);
	err = wait_reg(REG_IS, IS_UCCS, IS_UCCS, TIMEOUT_REG_MS);
	if (err != 0) {
		return err;
	}
	if ((mmio_read_32(REG_UCMDARG2) & 0xffU) != 0U) {
		return -EIO;
	}
	*value = mmio_read_32(REG_UCMDARG3);
	return 0;
}

static uint32_t dme_get(uint32_t attr)
{
	uint32_t value = 0U;

	return (uic_command(DME_GET, attr, &value) == 0) ? value : 0U;
}

static int query(uint8_t function, uint8_t opcode, uint8_t idn, uint32_t *value)
{
	struct upiu *req = new_request(UPIU_QUERY_REQ);
	int err;

	req->function = function;
	req->specific[0] = opcode;
	req->specific[1] = idn;
	err = send_request(0U, 0U);
	if (err != 0) {
		return err;
	}
	if (ucd.rsp.response != 0U) {
		return -EIO;
	}
	/* value of an attribute or a flag: big endian, bytes 20 to 23 of the unit */
	*value = ((uint32_t)ucd.rsp.specific[8] << 24) | ((uint32_t)ucd.rsp.specific[9] << 16) |
		 ((uint32_t)ucd.rsp.specific[10] << 8) | ucd.rsp.specific[11];
	return 0;
}

static int device_init(void)
{
	const uint64_t end = deadline(TIMEOUT_CMD_MS);
	uint32_t value;
	int err;

	(void)new_request(UPIU_NOP_OUT);
	err = send_request(0U, 0U);
	if (err == 0) {
		err = query(QUERY_FUNC_WRITE, QUERY_SET_FLAG, FLAG_DEVICE_INIT, &value);
	}
	/* the device clears the flag when it is ready */
	do {
		if (err == 0) {
			err = query(QUERY_FUNC_READ, QUERY_READ_FLAG, FLAG_DEVICE_INIT, &value);
		}
		if ((err != 0) || ((value & 1U) == 0U)) {
			return err;
		}
	} while (read_cntpct_el0() < end);
	return -ETIMEDOUT;
}

/* All connected lanes in the highest gear, series B. */
static int power_mode(uint32_t *gear, uint32_t *lanes)
{
	const uint32_t tx = dme_get(PA_CONNECTEDTXDATALANES);
	const uint32_t rx = dme_get(PA_CONNECTEDRXDATALANES);
	const uint32_t hs = dme_get(PA_MAXRXHSGEAR);
	const uint32_t set[][2] = {
		{ PA_ACTIVETXDATALANES, tx }, { PA_ACTIVERXDATALANES, rx },
		{ PA_TXGEAR, hs }, { PA_RXGEAR, hs }, { PA_HSSERIES, HS_SERIES_B },
		{ PA_PWRMODE, PWRMODE_FAST_BOTH },
	};
	int err;

	if ((tx == 0U) || (rx == 0U) || (hs == 0U)) {
		return -EIO;
	}
	for (unsigned int i = 0U; i < ARRAY_SIZE(set); i++) {
		uint32_t value = set[i][1];

		err = uic_command(DME_SET, set[i][0], &value);
		if (err != 0) {
			return err;
		}
	}
	err = wait_reg(REG_IS, IS_UPMS, IS_UPMS, TIMEOUT_REG_MS);
	if (err != 0) {
		return err;
	}
	*gear = hs;
	*lanes = rx;
	return ((mmio_read_32(REG_HCS) & HCS_UPMCRS_MASK) == HCS_UPMCRS_LOCAL) ? 0 : -EIO;
}

int msoc_ufs_init(void)
{
	const char *step = "host reset";
	uint32_t value = 0U, gear = 0U, lanes = 0U;
	int err;

	mmio_write_32(HCI_SW_RST, SW_RST_ALL);
	err = wait_reg(HCI_SW_RST, SW_RST_ALL, 0U, TIMEOUT_REG_MS);
	if (err != 0) {
		goto out;
	}
	mmio_write_32(HCI_GPIO_OUT, 0U);
	(void)wait_reg(HCI_GPIO_OUT, 0U, 1U, 1U);	/* never true: 1 ms of RST_n */
	mmio_write_32(HCI_GPIO_OUT, 1U);
	mmio_write_32(REG_HCE, 1U);
	err = wait_reg(REG_HCE, 1U, 1U, TIMEOUT_REG_MS);
	if (err == 0) {
		err = wait_reg(REG_HCS, HCS_UCRDY, HCS_UCRDY, TIMEOUT_REG_MS);
	}
	if (err != 0) {
		goto out;
	}

	step = "link";
	err = uic_command(DME_LINKSTARTUP, 0U, &value);
	if (err == 0) {
		err = wait_reg(REG_HCS, HCS_DP | HCS_UTRLRDY, HCS_DP | HCS_UTRLRDY,
			       TIMEOUT_REG_MS);
	}
	if (err != 0) {
		goto out;
	}

	step = "device";
	err = set_request_list();
	if (err == 0) {
		err = device_init();
	}
	if (err != 0) {
		goto out;
	}

	step = "power mode";
	err = power_mode(&gear, &lanes);
	if (err != 0) {
		goto out;
	}

	step = "boot unit";
	err = query(QUERY_FUNC_READ, QUERY_READ_ATTR, ATTR_BOOT_LUN_EN, &value);
	if ((err == 0) && (value != 1U) && (value != 2U)) {
		err = -ENODEV;		/* booting from the device is switched off */
	}
	if (err == 0) {
		NOTICE("iROM: UFS: HS gear %u, %u lanes, boot unit %c\n", gear, lanes,
		       (value == 1U) ? 'A' : 'B');
		return 0;
	}
out:
	ERROR("UFS: %s failed (%d)\n", step, err);
	return err;
}
#endif /* IMAGE_BL1 */

#if defined(IMAGE_BL2)
int msoc_ufs_take_over(void)
{
	if (((mmio_read_32(REG_HCE) & 1U) == 0U) || ((mmio_read_32(REG_HCS) & HCS_DP) == 0U)) {
		ERROR("UFS: the boot ROM left no link\n");
		return -ENODEV;
	}
	return set_request_list();
}

/*
 * Called with the MMU off, at the very end of EPBL. The bootloader starts again with a reset
 * of the host. The next owner must not find the controller working on anything of the secure
 * world: stop it first.
 */
void msoc_ufs_release(void)
{
	mmio_write_32(REG_HCE, 0U);
	if (wait_reg(REG_HCE, 1U, 0U, TIMEOUT_REG_MS) != 0) {
		ERROR("UFS: the controller does not stop\n");
		panic();
	}
	mmio_write_32(MSOC_D_TZPC_UFS_BASE + MSOC_TZPC_DECPROT0SET, MSOC_TZPC_UFS_NONSECURE);
	dsb();
}
#endif /* IMAGE_BL2 */

int msoc_ufs_read_boot(uint64_t offset, uintptr_t buf, size_t size)
{
	const uint32_t block = (uint32_t)(offset / MSOC_UFS_BLOCK_SIZE);
	const uint32_t count = (uint32_t)(size / MSOC_UFS_BLOCK_SIZE);
	int err = -EIO;

	if (((offset | size) % MSOC_UFS_BLOCK_SIZE != 0U) || ((buf & 3U) != 0U) ||
	    (count == 0U) || (size > (size_t)PRDT_ENTRIES * PRDT_MAX_BYTES)) {
		return -EINVAL;
	}

	/* the first command after a reset of the device ends with a unit attention */
	for (unsigned int i = 0U; i < 3U; i++) {
		struct upiu *req = new_request(UPIU_COMMAND);
		unsigned int n = 0U;

		for (size_t done = 0U; done < size; done += PRDT_MAX_BYTES, n++) {
			const uint64_t addr = (uint64_t)buf + done;

			ucd.prdt[n].addr = (uint32_t)addr;
			ucd.prdt[n].addru = (uint32_t)(addr >> 32);
			ucd.prdt[n].reserved = 0U;
			ucd.prdt[n].size = (uint32_t)MIN(size - done, (size_t)PRDT_MAX_BYTES) - 1U;
		}
		req->flags = UPIU_FLAG_READ;
		req->lun = WLUN_BOOT;
		req->specific[0] = (uint8_t)(size >> 24);
		req->specific[1] = (uint8_t)(size >> 16);
		req->specific[2] = (uint8_t)(size >> 8);
		req->specific[3] = (uint8_t)size;
		req->specific[4] = SCSI_READ10;
		req->specific[6] = (uint8_t)(block >> 24);
		req->specific[7] = (uint8_t)(block >> 16);
		req->specific[8] = (uint8_t)(block >> 8);
		req->specific[9] = (uint8_t)block;
		req->specific[11] = (uint8_t)(count >> 8);
		req->specific[12] = (uint8_t)count;

		err = send_request(UTRD_DIR_READ, n);
		if (err != 0) {
			break;
		}
		if ((ucd.rsp.response == 0U) && (ucd.rsp.status == 0U)) {
			/* a residual count means that not everything was there */
			return ((ucd.rsp.specific[0] | ucd.rsp.specific[1] |
				 ucd.rsp.specific[2] | ucd.rsp.specific[3]) == 0U) ? 0 : -EIO;
		}
		err = -EIO;
		if (ucd.rsp.status != SCSI_CHECK_CONDITION) {
			break;
		}
	}
	ERROR("UFS: read of %zu bytes at 0x%llx failed (%d), status 0x%x\n", size,
	      (unsigned long long)offset, err, ucd.rsp.status);
	return err;
}
