// SPDX-License-Identifier: GPL-2.0
/*
 * msoc_fmp_test: gives FMP a wrapping key on a machine without a secure world
 * (-M msoc,secure=off), where the registers for it are open to everyone. For
 * scripts/ufs_test.sh; to be loaded before the UFS driver, which finds the key mode set. With
 * a secure world the writes have no effect and the module does not load.
 *
 *   pbk=<64 hex digits> iv=<24 hex digits>
 *   /sys/module/msoc_fmp_test/parameters/valid   KW_VALID: 0 takes the key away
 */
#include <linux/hex.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/unaligned.h>

/* machine/include/hw/arm/msoc_ufs.h */
#define UFS_KW_BASE	0x38021000
#define KW_PBK0		0x00
#define KW_IV0		0x20
#define KW_VALID	0x30
#define UFS_FMP_KWMODE	0x381ba000
#define KW_WRAPPED	0

static void __iomem *kw;

static char *pbk = "", *iv = "";
module_param(pbk, charp, 0);
module_param(iv, charp, 0);

static int valid_set(const char *val, const struct kernel_param *kp)
{
	bool on;
	int ret = kstrtobool(val, &on);

	if (!ret && kw)
		writel(on, kw + KW_VALID);
	return ret;
}

static int valid_get(char *buf, const struct kernel_param *kp)
{
	return sysfs_emit(buf, "%u\n", kw ? readl(kw + KW_VALID) : 0);
}

static const struct kernel_param_ops valid_ops = { .set = valid_set, .get = valid_get };
module_param_cb(valid, &valid_ops, NULL, 0600);

static int __init msoc_fmp_test_init(void)
{
	void __iomem *mode;
	u8 key[32], nonce[12];

	if (strlen(pbk) != 2 * sizeof(key) || hex2bin(key, pbk, sizeof(key)) ||
	    strlen(iv) != 2 * sizeof(nonce) || hex2bin(nonce, iv, sizeof(nonce)))
		return -EINVAL;
	mode = ioremap(UFS_FMP_KWMODE, 4);
	kw = ioremap(UFS_KW_BASE, 0x1000);
	if (!mode || !kw)
		return -ENOMEM;

	writel(KW_WRAPPED, mode);
	iounmap(mode);
	for (int i = 0; i < sizeof(key); i += 4)
		writel(get_unaligned_le32(key + i), kw + KW_PBK0 + i);
	for (int i = 0; i < sizeof(nonce); i += 4)
		writel(get_unaligned_le32(nonce + i), kw + KW_IV0 + i);
	writel(1, kw + KW_VALID);
	if (readl(kw + KW_VALID) == 1)
		return 0;
	iounmap(kw);
	return -EPERM;
}

static void __exit msoc_fmp_test_exit(void)
{
	iounmap(kw);
}

module_init(msoc_fmp_test_init);
module_exit(msoc_fmp_test_exit);
MODULE_DESCRIPTION("Wrapping key for FMP on a machine without a secure world");
MODULE_LICENSE("GPL");
