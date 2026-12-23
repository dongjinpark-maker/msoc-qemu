// SPDX-License-Identifier: GPL-2.0-only
/*
 * msoc: wrapped keys for the UFS driver, from the FMP trusted app (trusty/app/fmp).
 *
 * blk-crypto asks with the lock of the crypto profile held, so encrypted I/O waits until a
 * request here is over. Hence:
 *  - a request is given up after FMP_KW_TIMEOUT, everything included;
 *  - memory is allocated without I/O;
 *  - what may take longer, opening and closing a channel, is left to a work queue.
 * One wait is not covered: another user of Trusty's IPC driver that holds one of the driver's
 * locks while it waits for memory.
 *
 * Nothing is asked when the module loads (first-stage init, which stops if a module fails):
 * the channel is opened for the first request and kept.
 */
#define pr_fmt(fmt) KBUILD_MODNAME ": " fmt

#include <linux/delay.h>
#include <linux/err.h>
#include <linux/jiffies.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/sched/mm.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/trusty/trusty_ipc.h>
#include <linux/wait.h>
#include <linux/workqueue.h>

#include <exynos-fmp-kw.h>
#include <fmp_kw_msg.h>

#define FMP_KW_TIMEOUT	(10 * HZ)

static_assert(FMP_KW_RAW_KEY_SIZE == FMP_KW_CLASS_KEY_BYTES);
static_assert(FMP_KW_LT_KEY_SIZE == FMP_KW_LT_BYTES);
static_assert(FMP_KW_EPH_KEY_SIZE == FMP_KW_EPH_BYTES);
static_assert(FMP_KW_SECRET_SIZE == FMP_KW_SW_SECRET_BYTES);

enum fmp_chan_state {
	FMP_CHAN_OPENING,
	FMP_CHAN_IDLE,
	FMP_CHAN_ASKED,		/* a request is out */
	FMP_CHAN_ANSWERED,	/* reply is valid */
	FMP_CHAN_GONE,		/* of no use any more */
};

/* one channel, from fmp_chan_open() until the IPC driver has no more use for it */
struct fmp_chan {
	struct tipc_chan *tipc;
	struct work_struct open_work;
	struct work_struct close_work;
	wait_queue_head_t wait;
	spinlock_t lock;	/* state, reply */
	enum fmp_chan_state state;
	int error;		/* why it is GONE */
	struct fmp_kw_msg reply;
};

static DEFINE_MUTEX(fmp_kw_mutex);	/* one request at a time; the two below */
static struct fmp_chan *fmp_kw_chan;
static u32 fmp_kw_seq;
/* ordered: a channel is closed after it was opened */
static struct workqueue_struct *fmp_kw_wq;

static void fmp_chan_gone(struct fmp_chan *ch, int error)
{
	spin_lock(&ch->lock);
	if (ch->state != FMP_CHAN_GONE) {
		ch->state = FMP_CHAN_GONE;
		ch->error = error;
	}
	spin_unlock(&ch->lock);
	wake_up_all(&ch->wait);
}

/* The callbacks run in process context, from the IPC driver's receive work. */
static void fmp_chan_event(void *arg, int event)
{
	struct fmp_chan *ch = arg;

	if (event != TIPC_CHANNEL_CONNECTED) {
		fmp_chan_gone(ch, -ENOTCONN);
		return;
	}
	spin_lock(&ch->lock);
	if (ch->state == FMP_CHAN_OPENING)
		ch->state = FMP_CHAN_IDLE;
	spin_unlock(&ch->lock);
	wake_up_all(&ch->wait);
}

static struct tipc_msg_buf *fmp_chan_msg(void *arg, struct tipc_msg_buf *mb)
{
	struct fmp_chan *ch = arg;
	size_t len = mb_avail_data(mb);
	void *data = mb_get_data(mb, len);
	bool ok = false;

	spin_lock(&ch->lock);
	if (ch->state == FMP_CHAN_ASKED && len == sizeof(ch->reply)) {
		memcpy(&ch->reply, data, len);
		ch->state = FMP_CHAN_ANSWERED;
		ok = true;
	}
	spin_unlock(&ch->lock);
	/* the buffer goes back to the driver and may hold a secret */
	memzero_explicit(data, len);
	if (ok)
		wake_up_all(&ch->wait);
	else
		fmp_chan_gone(ch, -EPROTO);
	return mb;
}

static void fmp_chan_release(void *arg)
{
	kfree_sensitive(arg);
}

static const struct tipc_chan_ops fmp_chan_ops = {
	.handle_event = fmp_chan_event,
	.handle_msg = fmp_chan_msg,
	.handle_release = fmp_chan_release,
};

static void fmp_chan_open_work(struct work_struct *work)
{
	struct fmp_chan *ch = container_of(work, struct fmp_chan, open_work);
	unsigned int noio = memalloc_noio_save();
	struct tipc_chan *tipc = tipc_create_channel(NULL, &fmp_chan_ops, ch);
	int ret;

	if (IS_ERR(tipc)) {
		ret = PTR_ERR(tipc);
	} else {
		ch->tipc = tipc;
		ret = tipc_chan_connect(tipc, FMP_KW_PORT);
	}
	if (ret)
		fmp_chan_gone(ch, ret);
	memalloc_noio_restore(noio);
}

static void fmp_chan_close_work(struct work_struct *work)
{
	struct fmp_chan *ch = container_of(work, struct fmp_chan, close_work);
	unsigned int noio = memalloc_noio_save();

	if (ch->tipc) {
		tipc_chan_shutdown(ch->tipc);
		tipc_chan_destroy(ch->tipc);	/* ends in fmp_chan_release() */
	} else {
		fmp_chan_release(ch);
	}
	memalloc_noio_restore(noio);
}

static void fmp_chan_drop(void)
{
	if (fmp_kw_chan)
		queue_work(fmp_kw_wq, &fmp_kw_chan->close_work);
	fmp_kw_chan = NULL;
}

static long time_left(unsigned long deadline)
{
	return max_t(long, deadline - jiffies, 0);
}

/* waits until the state is not @state; 0, or what became of the channel */
static int fmp_chan_wait(struct fmp_chan *ch, enum fmp_chan_state state, unsigned long deadline)
{
	if (!wait_event_timeout(ch->wait, READ_ONCE(ch->state) != state, time_left(deadline)))
		return -ETIMEDOUT;
	return READ_ONCE(ch->state) == FMP_CHAN_GONE ? ch->error : 0;
}

static int fmp_chan_open(unsigned long deadline)
{
	struct fmp_chan *ch;
	int ret;

	if (fmp_kw_chan && READ_ONCE(fmp_kw_chan->state) == FMP_CHAN_IDLE)
		return 0;
	for (;;) {
		fmp_chan_drop();
		ch = kzalloc(sizeof(*ch), GFP_KERNEL);
		if (!ch)
			return -ENOMEM;
		INIT_WORK(&ch->open_work, fmp_chan_open_work);
		INIT_WORK(&ch->close_work, fmp_chan_close_work);
		init_waitqueue_head(&ch->wait);
		spin_lock_init(&ch->lock);
		fmp_kw_chan = ch;
		queue_work(fmp_kw_wq, &ch->open_work);
		ret = fmp_chan_wait(ch, FMP_CHAN_OPENING, deadline);
		/* early in the boot: Trusty's IPC device is not there yet, or not online */
		if ((ret != -ENOENT && ret != -ENODEV) || !time_left(deadline))
			return ret;
		msleep(20);
	}
}

static int fmp_chan_send(struct fmp_chan *ch, const struct fmp_kw_msg *msg, unsigned long deadline)
{
	struct tipc_msg_buf *mb;
	int ret;

	mb = tipc_chan_get_txbuf_timeout(ch->tipc, jiffies_to_msecs(time_left(deadline)));
	if (IS_ERR(mb))
		return PTR_ERR(mb);
	if (mb_avail_space(mb) < sizeof(*msg)) {
		tipc_chan_put_txbuf(ch->tipc, mb);
		return -EMSGSIZE;
	}
	memcpy(mb_put_data(mb, sizeof(*msg)), msg, sizeof(*msg));

	spin_lock(&ch->lock);
	if (ch->state == FMP_CHAN_IDLE)
		ch->state = FMP_CHAN_ASKED;
	spin_unlock(&ch->lock);
	ret = tipc_chan_queue_msg(ch->tipc, mb);
	if (ret)
		tipc_chan_put_txbuf(ch->tipc, mb);
	return ret;
}

/* one request with its response; msg is the request and becomes the response */
static int fmp_kw_exchange(struct fmp_kw_msg *msg, unsigned long deadline)
{
	struct fmp_chan *ch;
	int ret;

	ret = fmp_chan_open(deadline);
	if (ret)
		return ret;
	ch = fmp_kw_chan;
	msg->version = FMP_KW_MSG_VERSION;
	msg->seq = ++fmp_kw_seq;
	ret = fmp_chan_send(ch, msg, deadline) ?: fmp_chan_wait(ch, FMP_CHAN_ASKED, deadline);
	if (ret)
		return ret;

	spin_lock(&ch->lock);
	if (ch->state != FMP_CHAN_ANSWERED)
		ret = ch->error;
	else if (ch->reply.version != msg->version || ch->reply.seq != msg->seq ||
		 ch->reply.cmd != (msg->cmd | FMP_KW_RESPONSE))
		ret = -EPROTO;
	else
		ch->state = FMP_CHAN_IDLE;
	*msg = ch->reply;
	memzero_explicit(&ch->reply, sizeof(ch->reply));
	spin_unlock(&ch->lock);
	return ret;
}

/*
 * exynos-fmp-kw.h says which errors come back. -EINVAL, -EOPNOTSUPP and -ENOTTY never do.
 */
static int fmp_kw_request(enum fmp_kw_cmd cmd, const u8 *in, size_t in_len, u8 *out, size_t out_len)
{
	static const char * const names[] = {
		[FMP_KW_GENERATE] = "generate", [FMP_KW_IMPORT] = "import",
		[FMP_KW_PREPARE] = "prepare", [FMP_KW_DERIVE_SW_SECRET] = "derive secret",
	};
	struct fmp_kw_msg msg = { .cmd = cmd, .len = in_len };
	unsigned long deadline = jiffies + FMP_KW_TIMEOUT;
	unsigned int noio = memalloc_noio_save();
	int ret;

	if (in_len)
		memcpy(msg.data, in, in_len);
	mutex_lock(&fmp_kw_mutex);
	ret = fmp_kw_exchange(&msg, deadline);
	if (ret) {
		/* a late answer must not meet the next request */
		fmp_chan_drop();
		pr_err_ratelimited("%s: no answer from Trusty (%d)\n", names[cmd], ret);
		ret = ret == -ETIMEDOUT ? ret : -EIO;
	} else if (msg.status == FMP_KW_BAD_KEY) {
		pr_err_ratelimited("%s: not a key of this device, or of another boot\n", names[cmd]);
		ret = -EBADMSG;
	} else if (msg.status != FMP_KW_OK || msg.len != out_len) {
		pr_err_ratelimited("%s: refused (status %u, %u bytes)\n", names[cmd], msg.status,
				   msg.len);
		ret = -EIO;
	} else {
		memcpy(out, msg.data, out_len);
	}
	mutex_unlock(&fmp_kw_mutex);
	memzero_explicit(&msg, sizeof(msg));
	memalloc_noio_restore(noio);
	return ret;
}

static int fmp_kw_generate(u8 lt_key[FMP_KW_LT_KEY_SIZE])
{
	return fmp_kw_request(FMP_KW_GENERATE, NULL, 0, lt_key, FMP_KW_LT_KEY_SIZE);
}

static int fmp_kw_import(const u8 raw_key[FMP_KW_RAW_KEY_SIZE], u8 lt_key[FMP_KW_LT_KEY_SIZE])
{
	return fmp_kw_request(FMP_KW_IMPORT, raw_key, FMP_KW_RAW_KEY_SIZE, lt_key,
			      FMP_KW_LT_KEY_SIZE);
}

static int fmp_kw_prepare(const u8 lt_key[FMP_KW_LT_KEY_SIZE], u8 eph_key[FMP_KW_EPH_KEY_SIZE])
{
	return fmp_kw_request(FMP_KW_PREPARE, lt_key, FMP_KW_LT_KEY_SIZE, eph_key,
			      FMP_KW_EPH_KEY_SIZE);
}

static int fmp_kw_derive_sw_secret(const u8 eph_key[FMP_KW_EPH_KEY_SIZE],
				   u8 secret[FMP_KW_SECRET_SIZE])
{
	return fmp_kw_request(FMP_KW_DERIVE_SW_SECRET, eph_key, FMP_KW_EPH_KEY_SIZE, secret,
			      FMP_KW_SECRET_SIZE);
}

static const struct exynos_fmp_kw_ops fmp_kw_ops = {
	.generate = fmp_kw_generate,
	.import = fmp_kw_import,
	.prepare = fmp_kw_prepare,
	.derive_sw_secret = fmp_kw_derive_sw_secret,
};

static int __init fmp_kw_init(void)
{
	int ret;

	fmp_kw_wq = alloc_ordered_workqueue("fmp_kw", WQ_MEM_RECLAIM);
	if (!fmp_kw_wq)
		return -ENOMEM;
	ret = exynos_fmp_kw_register(&fmp_kw_ops);
	if (ret)
		destroy_workqueue(fmp_kw_wq);
	return ret;
}
module_init(fmp_kw_init);
/* no module_exit: the UFS driver may call at any time */

MODULE_DESCRIPTION("wrapped keys for FMP from the FMP trusted app");
MODULE_LICENSE("GPL");
