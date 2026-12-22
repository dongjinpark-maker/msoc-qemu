/*
 * msoc: calls of the normal world into EL3_Monitor (SiP service of the SMC calling convention)
 *
 * The calls are the ones the UFS driver of the Exynos kernel makes for FMP, the inline
 * encryption of the UFS block, with that driver's function numbers and arguments. Which keys
 * the key slots take is a register that only secure software can write; the driver asks for it.
 *
 *   SMC_CMD_FMP         0, FMP_EMBEDDED, mode    choose the key mode (when the driver starts)
 *   SMC_CMD_FMP_RESUME  0, FMP_EMBEDDED, 0       choose it again after the block lost its state
 *   SMC_CMD_SMU         command, FMP_EMBEDDED, 0 access regions of the UFS block: the block
 *                                                has none, so nothing to do
 *
 * The answer is 0, or a negative number when the request is refused. Only raw keys are
 * supported: there is no source of hardware-wrapped keys, and no mode with keys in the PRDT.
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
#define SMC_CMD_FMP_RESUME	U(0x820018F0)
#define SMC_CMD_FMP		U(0x820018F1)

#define FMP_EMBEDDED		0U
#define KEYS_IN_KEYSLOT		1U

static bool fmp_raw_keys;

/* Without the UFS block (a machine started without it) the register does not keep the value. */
static int fmp_set_raw_keys(void)
{
	mmio_write_32(MSOC_UFS_FMP_KWMODE, KEYS_IN_KEYSLOT);
	return mmio_read_32(MSOC_UFS_FMP_KWMODE) == KEYS_IN_KEYSLOT ? 0 : -ENODEV;
}

static int fmp_choose_mode(uint32_t id, uint32_t mode)
{
	int ret;

	if (id != FMP_EMBEDDED || mode != KEYS_IN_KEYSLOT) {
		WARN("FMP: key mode %u of block %u is not supported\n", mode, id);
		return -EINVAL;
	}
	ret = fmp_set_raw_keys();
	if (ret == 0 && !fmp_raw_keys) {
		fmp_raw_keys = true;
		NOTICE("FMP: raw keys in the key slots\n");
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
		SMC_RET1(handle, fmp_raw_keys ? fmp_set_raw_keys() : 0);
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
