// SPDX-License-Identifier: GPL-2.0
/*
 * msoc_esca_test: uses the ESCA driver (modules/esca) the way its consumers in the vendor
 * kernel do, through esca_ipc_request_channel() and esca_ipc_send_data(), and checks what
 * the firmware of the msoc machine (subsys/esca) answers. /dev/msoc_esca_test, one ioctl.
 *
 * A consumer names its channel with the "esca-ipc-channel" property of its device tree
 * node. This module has no node of its own in the machine's device tree; it hands the driver
 * a node that consists of that one property.
 */
#include <linux/completion.h>
#include <linux/fs.h>
#include <linux/ktime.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>

#include <dt-bindings/soc/samsung/s5e9965-esca-ipc.h>
#include <soc/samsung/esca.h>

#include "msoc_esca_test.h"

/* subsys/esca/framework.c */
#define IPC_TEST		(1U << 23)
#define IPC_ID(n)		((u32)(n) << 26)
#define TEST_NOTIFY		0x4e4f5449
#define ERR_NOPLUGIN		10

enum { CH_FRAMEWORK, CH_IRQSYNC, CH_NOTI, CH_ASYNC, NUM_CH };

struct test_channel {
	__be32 id_be;
	struct property prop;
	struct device_node node;
	unsigned int id;
	unsigned int size;
};

struct test_layer {
	struct test_channel ch[NUM_CH];
	/* what the callbacks of the two queued channels took */
	spinlock_t lock;
	struct completion noti;
	u32 noti_data[4];
	u32 noti_count;
	struct completion async;
	u32 async_data[4];
};

static const u32 channel_ids[2][NUM_CH] = {
	[MSOC_ESCA_LAYER_PHY] = { ESCA_IPC_PHY__FRAMEWORK, ESCA_IPC_PHY__FVP_CAL,
				  ESCA_IPC_PHY__NOTI_DVFS, ESCA_IPC_PHY__NOTI_FS },
	[MSOC_ESCA_LAYER_APP] = { ESCA_IPC_APP__FRAMEWORK, ESCA_IPC_APP__DM,
				  ESCA_IPC_APP__NOTI_TMU, ESCA_IPC_APP__DM_REQ },
};

static struct test_layer layers[2];
static DEFINE_MUTEX(queued_lock);	/* one user of the queued channels at a time */

static void noti_cb(struct test_layer *l, unsigned int *cmd, unsigned int size)
{
	unsigned long flags;

	spin_lock_irqsave(&l->lock, flags);
	memcpy(l->noti_data, cmd, sizeof(l->noti_data));
	l->noti_count++;
	spin_unlock_irqrestore(&l->lock, flags);
	complete(&l->noti);
}

static void async_cb(struct test_layer *l, unsigned int *cmd, unsigned int size)
{
	unsigned long flags;

	spin_lock_irqsave(&l->lock, flags);
	memcpy(l->async_data, cmd, sizeof(l->async_data));
	spin_unlock_irqrestore(&l->lock, flags);
	complete(&l->async);
}

static void phy_noti_cb(unsigned int *cmd, unsigned int size)
{
	noti_cb(&layers[MSOC_ESCA_LAYER_PHY], cmd, size);
}

static void app_noti_cb(unsigned int *cmd, unsigned int size)
{
	noti_cb(&layers[MSOC_ESCA_LAYER_APP], cmd, size);
}

static void phy_async_cb(unsigned int *cmd, unsigned int size)
{
	async_cb(&layers[MSOC_ESCA_LAYER_PHY], cmd, size);
}

static void app_async_cb(unsigned int *cmd, unsigned int size)
{
	async_cb(&layers[MSOC_ESCA_LAYER_APP], cmd, size);
}

static int send(struct test_channel *c, u32 *cmd)
{
	struct ipc_config cfg = { .cmd = cmd, .response = true };

	return esca_ipc_send_data(c->id, &cfg);
}

static void account(struct msoc_esca_test_req *r, u64 ns, bool ok, int err, const u32 *words)
{
	if (ok)
		r->ok++;
	else
		r->fail++;
	if (err && !r->err)
		r->err = err;
	if (!r->min_ns || ns < r->min_ns)
		r->min_ns = ns;
	if (ns > r->max_ns)
		r->max_ns = ns;
	r->total_ns += ns;
	memcpy(r->last, words, sizeof(r->last));
}

static void run_loopback(struct test_layer *l, struct msoc_esca_test_req *r)
{
	struct test_channel *c = &l->ch[CH_FRAMEWORK];
	u32 prev = 0;

	for (u32 i = 0; i < r->count; i++) {
		u32 cmd[4] = { IPC_TEST | IPC_ID(i & 7), 0x5a000000 | i, 0, 0 };
		u32 tick0 = esca_get_gptimer();
		u64 t = ktime_get_ns();
		int err = send(c, cmd);
		bool ok;

		t = ktime_get_ns() - t;
		/*
		 * The words come back with the request's id field; word 2 counts the firmware's
		 * TEST requests (other callers may be in between) and word 3 is its RTC tick.
		 */
		ok = !err && (cmd[0] & IPC_TEST) && ((cmd[0] >> 26) & 7) == (i & 7) &&
		     cmd[1] == (0x5a000000 | i) && (!i || (s32)(cmd[2] - prev) > 0) &&
		     (s32)(cmd[3] - tick0) >= 0 && (s32)(esca_get_gptimer() - cmd[3]) >= 0;
		prev = cmd[2];
		account(r, t, ok, err, cmd);
	}
	r->busy = is_esca_ipc_busy(c->id);
}

static void run_irqsync(struct test_layer *l, struct msoc_esca_test_req *r)
{
	struct test_channel *c = &l->ch[CH_IRQSYNC];

	for (u32 i = 0; i < r->count; i++) {
		u32 cmd[4] = { 0x11, 0x22220000 | i, 0, 0 };
		u64 t = ktime_get_ns();
		int err = send(c, cmd);

		t = ktime_get_ns() - t;
		/* no plugin behind this channel in the firmware of this machine */
		account(r, t, !err && cmd[0] == 0x11 && cmd[1] == ERR_NOPLUGIN, err, cmd);
	}
	r->busy = is_esca_ipc_busy(c->id);
}

static void run_notify(struct test_layer *l, struct msoc_esca_test_req *r)
{
	struct test_channel *fw = &l->ch[CH_FRAMEWORK], *noti = &l->ch[CH_NOTI];
	unsigned long flags;

	mutex_lock(&queued_lock);
	for (u32 i = 0; i < r->count; i++) {
		u32 cmd[4] = { IPC_TEST, TEST_NOTIFY, noti->id & ESCA_IPC_CH_MASK, 0xc0de0000 | i };
		u32 got[4], before;
		u64 t;
		int err;
		bool ok;

		spin_lock_irqsave(&l->lock, flags);
		before = l->noti_count;
		spin_unlock_irqrestore(&l->lock, flags);
		reinit_completion(&l->noti);

		t = ktime_get_ns();
		err = send(fw, cmd);
		ok = !err && cmd[1] == 0 &&
		     wait_for_completion_timeout(&l->noti, msecs_to_jiffies(1000));
		t = ktime_get_ns() - t;

		spin_lock_irqsave(&l->lock, flags);
		memcpy(got, l->noti_data, sizeof(got));
		ok = ok && l->noti_count == before + 1;
		spin_unlock_irqrestore(&l->lock, flags);
		ok = ok && got[0] == TEST_NOTIFY && got[1] == (0xc0de0000 | i);
		account(r, t, ok, err, got);
	}
	r->busy = is_esca_ipc_busy(noti->id);
	mutex_unlock(&queued_lock);
}

static void run_async(struct test_layer *l, struct msoc_esca_test_req *r)
{
	struct test_channel *c = &l->ch[CH_ASYNC];
	unsigned long flags;

	mutex_lock(&queued_lock);
	for (u32 i = 0; i < r->count; i++) {
		u32 cmd[4] = { 0x33, 0x44440000 | i, 0, 0 };
		u32 got[4];
		u64 t;
		int err;
		bool ok;

		reinit_completion(&l->async);
		t = ktime_get_ns();
		err = send(c, cmd);		/* returns after the acknowledgement */
		ok = !err && wait_for_completion_timeout(&l->async, msecs_to_jiffies(1000));
		t = ktime_get_ns() - t;

		spin_lock_irqsave(&l->lock, flags);
		memcpy(got, l->async_data, sizeof(got));
		spin_unlock_irqrestore(&l->lock, flags);
		ok = ok && got[0] == 0x33 && got[1] == ERR_NOPLUGIN;
		account(r, t, ok, err, got);
	}
	r->busy = is_esca_ipc_busy(c->id);
	mutex_unlock(&queued_lock);
}

static long msoc_esca_test_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *argp = (void __user *)arg;
	struct msoc_esca_test_req r;
	struct test_layer *l;

	if (cmd != MSOC_ESCA_TEST_IOC_RUN)
		return -ENOTTY;
	if (copy_from_user(&r, argp, sizeof(r)))
		return -EFAULT;
	if (r.layer > MSOC_ESCA_LAYER_APP || r.count > 100000)
		return -EINVAL;
	l = &layers[r.layer];
	r.ok = r.fail = r.busy = 0;
	r.err = 0;
	r.min_ns = r.max_ns = r.total_ns = 0;
	memset(r.last, 0, sizeof(r.last));

	switch (r.op) {
	case MSOC_ESCA_OP_LOOPBACK:
		run_loopback(l, &r);
		break;
	case MSOC_ESCA_OP_IRQSYNC:
		run_irqsync(l, &r);
		break;
	case MSOC_ESCA_OP_NOTIFY:
		run_notify(l, &r);
		break;
	case MSOC_ESCA_OP_ASYNC:
		run_async(l, &r);
		break;
	default:
		return -EINVAL;
	}
	return copy_to_user(argp, &r, sizeof(r)) ? -EFAULT : 0;
}

static const struct file_operations msoc_esca_test_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = msoc_esca_test_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};

static struct miscdevice msoc_esca_test_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "msoc_esca_test",
	.fops = &msoc_esca_test_fops,
};

static int __init msoc_esca_test_init(void)
{
	static const ipc_callback cbs[2][NUM_CH] = {
		[MSOC_ESCA_LAYER_PHY] = { [CH_NOTI] = phy_noti_cb, [CH_ASYNC] = phy_async_cb },
		[MSOC_ESCA_LAYER_APP] = { [CH_NOTI] = app_noti_cb, [CH_ASYNC] = app_async_cb },
	};
	int ret;

	/* requests go to the driver's layers without a check that they are there */
	if (!get_esca_phy_num()) {
		pr_err("msoc_esca_test: the ESCA driver has no PHY layer (not bound to a device?)\n");
		return -ENODEV;
	}
	for (int i = 0; i < 2; i++) {
		struct test_layer *l = &layers[i];

		spin_lock_init(&l->lock);
		init_completion(&l->noti);
		init_completion(&l->async);
		for (int j = 0; j < NUM_CH; j++) {
			struct test_channel *c = &l->ch[j];

			c->id_be = cpu_to_be32(channel_ids[i][j]);
			c->prop.name = "esca-ipc-channel";
			c->prop.value = &c->id_be;
			c->prop.length = sizeof(c->id_be);
			c->node.properties = &c->prop;
			ret = esca_ipc_request_channel(&c->node, cbs[i][j], &c->id, &c->size);
			if (ret) {
				pr_err("msoc_esca_test: layer %d channel 0x%x: %d (is the ESCA driver bound?)\n",
				       i, channel_ids[i][j], ret);
				return -ENODEV;
			}
		}
	}
	ret = misc_register(&msoc_esca_test_dev);
	if (ret)
		return ret;
	pr_info("msoc_esca_test: loaded, %u words per message\n", layers[0].ch[0].size);

	/* a short run of every kind of request, so that loading the module already tells */
	for (u32 i = 0; i < 2; i++) {
		static const u32 counts[] = { 16, 4, 4, 4 };
		u32 bad = 0;
		u64 mean = 0;

		for (u32 op = MSOC_ESCA_OP_LOOPBACK; op <= MSOC_ESCA_OP_ASYNC; op++) {
			struct msoc_esca_test_req r = { .layer = i, .op = op, .count = counts[op] };

			switch (op) {
			case MSOC_ESCA_OP_LOOPBACK:
				run_loopback(&layers[i], &r);
				mean = r.total_ns / r.count;
				break;
			case MSOC_ESCA_OP_IRQSYNC:
				run_irqsync(&layers[i], &r);
				break;
			case MSOC_ESCA_OP_NOTIFY:
				run_notify(&layers[i], &r);
				break;
			default:
				run_async(&layers[i], &r);
				break;
			}
			bad += r.fail + (r.err ? 1 : 0);
		}
		pr_info("msoc_esca_test: %s layer: self-test %s (loopback %llu us)\n",
			i == MSOC_ESCA_LAYER_PHY ? "PHY" : "APP", bad ? "FAIL" : "PASS",
			mean / 1000);
	}
	return 0;
}

static void __exit msoc_esca_test_exit(void)
{
	misc_deregister(&msoc_esca_test_dev);
	/* the driver keeps no reference to the nodes; take the callbacks back */
	for (int i = 0; i < 2; i++)
		for (int j = 0; j < NUM_CH; j++)
			esca_ipc_request_channel(&layers[i].ch[j].node, NULL, &layers[i].ch[j].id,
						 &layers[i].ch[j].size);
	pr_info("msoc_esca_test: unloaded\n");
}

module_init(msoc_esca_test_init);
module_exit(msoc_esca_test_exit);

MODULE_DESCRIPTION("Test of the ESCA driver on the msoc QEMU machine");
MODULE_LICENSE("GPL");
