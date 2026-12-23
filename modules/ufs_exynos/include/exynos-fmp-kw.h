/* SPDX-License-Identifier: GPL-2.0 */
/*
 * msoc: who makes and prepares the wrapped keys of FMP.
 *
 * The UFS driver only moves wrapped keys into the key slots. Everything that needs a key in the
 * clear is done by the secure side that owns the wrapping keys; a module of its own talks to it
 * (modules/fmp_kw) and registers these functions. They run with the lock of the crypto profile
 * held: encrypted I/O waits for them.
 */
#ifndef EXYNOS_FMP_KW_H
#define EXYNOS_FMP_KW_H

#include <linux/types.h>

#define FMP_KW_RAW_KEY_SIZE	32	/* the key everything is derived from */
#define FMP_KW_LT_KEY_SIZE	64	/* wrapped for storage */
#define FMP_KW_EPH_KEY_SIZE	128	/* wrapped until the next boot, what the UFS driver gets */
#define FMP_KW_SECRET_SIZE	32

/*
 * Return 0 with all of the output written; -EBADMSG if the secure side does not accept the
 * wrapped key; another error (not -EINVAL, -EOPNOTSUPP or -ENOTTY, which would read as "this
 * device has no wrapped keys") if it could not be asked.
 */
struct exynos_fmp_kw_ops {
	int (*generate)(u8 lt_key[FMP_KW_LT_KEY_SIZE]);
	int (*import)(const u8 raw_key[FMP_KW_RAW_KEY_SIZE], u8 lt_key[FMP_KW_LT_KEY_SIZE]);
	int (*prepare)(const u8 lt_key[FMP_KW_LT_KEY_SIZE], u8 eph_key[FMP_KW_EPH_KEY_SIZE]);
	int (*derive_sw_secret)(const u8 eph_key[FMP_KW_EPH_KEY_SIZE],
				u8 secret[FMP_KW_SECRET_SIZE]);
};

/* For good: a module that registers has no way to be unloaded. -EBUSY if there is one already. */
int exynos_fmp_kw_register(const struct exynos_fmp_kw_ops *ops);

#endif
