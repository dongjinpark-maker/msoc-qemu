/*
 * msoc: calls of the normal world into EL3_Monitor (SiP service of the SMC calling convention)
 *
 * The calls are the ones the UFS driver of the Exynos kernel makes for FMP, the inline
 * encryption of the UFS block, with that driver's function numbers and arguments. Which keys
 * the key slots take is a register that only secure software can write; the driver asks for it.
 *
 *   SMC_CMD_FMP            0, FMP_EMBEDDED, mode    choose the key mode (when the driver starts)
 *   SMC_CMD_FMP_RESUME     0, FMP_EMBEDDED, 0       choose it again after the block lost its
 *                                                   state
 *   SMC_CMD_FMP_KW_SYSREG  0, 0, 0                  is the wrapping key there?
 *   SMC_CMD_SMU            command, FMP_EMBEDDED, 0 access regions of the UFS block: the block
 *                                                   has none, so nothing to do
 *
 * The answer is 0, or a negative number when the request is refused. Two modes: keys wrapped
 * by hardware, and raw keys; none with keys in the PRDT.
 *
 * On the SoC the monitor writes the wrapping key ("per-boot key") itself. Here the FMP trusted
 * app makes it and writes it (trusty/app/fmp), and does what the driver's SMC_CMD_FMP_SECRET
 * is for; the monitor never sees a key.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <common/debug.h>
#include <common/runtime_svc.h>
#include <lib/mmio.h>

#include <platform_def.h>

#define SMC_CMD_SMU		U(0x82001850)
#define SMC_CMD_FMP_KW_SYSREG	U(0x820018B0)
#define SMC_CMD_FMP_RESUME	U(0x820018F0)
#define SMC_CMD_FMP		U(0x820018F1)

#define FMP_EMBEDDED		0U
#define HW_KEYS_IN_KEYSLOT	0U
#define KEYS_IN_KEYSLOT		1U

/* modules/ufs_exynos/include/soc/samsung/exynos-smc.h */
#define FMP_KW_SYSREG_NOT_YET	(-11)

static bool fmp_mode_chosen;
static uint32_t fmp_mode;

/* The register keeps no value but 0 without the UFS block (a machine started without it). */
static int fmp_set_mode(uint32_t mode)
{
	mmio_write_32(MSOC_UFS_FMP_KWMODE, mode);
	return mmio_read_32(MSOC_UFS_FMP_KWMODE) == mode ? 0 : -ENODEV;
}

static int fmp_choose_mode(uint32_t id, uint32_t mode)
{
	int ret;

	if (id != FMP_EMBEDDED || (mode != HW_KEYS_IN_KEYSLOT && mode != KEYS_IN_KEYSLOT)) {
		WARN("FMP: key mode %u of block %u is not supported\n", mode, id);
		return -EINVAL;
	}
	ret = fmp_set_mode(mode);
	if (ret == 0 && !(fmp_mode_chosen && fmp_mode == mode)) {
		fmp_mode_chosen = true;
		fmp_mode = mode;
		NOTICE("FMP: %s keys in the key slots\n",
		       mode == KEYS_IN_KEYSLOT ? "raw" : "hardware-wrapped");
	}
	return ret;
}

static uintptr_t msoc_sip_handler(uint32_t smc_fid, u_register_t x1, u_register_t x2,
				  u_register_t x3, u_register_t x4, void *cookie,
				  void *handle, u_register_t flags)
{
	if (!is_caller_non_secure(flags)) {
		SMC_RET1(handle, SMC_UNK);
	}
	switch (smc_fid) {
	case SMC_CMD_FMP:
		SMC_RET1(handle, fmp_choose_mode((uint32_t)x2, (uint32_t)x3));
	case SMC_CMD_FMP_RESUME:
		SMC_RET1(handle, fmp_mode_chosen ? fmp_set_mode(fmp_mode) : 0);
	case SMC_CMD_FMP_KW_SYSREG:
		SMC_RET1(handle, (mmio_read_32(MSOC_UFS_KW_VALID) & 1U) != 0U ?
			 0 : FMP_KW_SYSREG_NOT_YET);
	case SMC_CMD_SMU:
		SMC_RET1(handle, 0);
	default:
		SMC_RET1(handle, SMC_UNK);
	}
}

DECLARE_RT_SVC(
	msoc_sip_svc,
	OEN_SIP_START,
	OEN_SIP_END,
	SMC_TYPE_FAST,
	NULL,
	msoc_sip_handler
);
