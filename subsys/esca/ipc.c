/*
 * ESCA firmware: IPC with the AP, the firmware side of esca_ipc_v3.c.
 *
 * One request at a time comes in through the mailbox: the AP writes up to four words to the
 * shared registers and raises the interrupt of a channel. The interrupt handler copies the
 * words into a response object in the SRAM and acknowledges with the address of that object
 * and IRQ_RESPONDED in the registers of the other direction. The request is then handled at
 * PendSV priority by the plugin the channel belongs to, and the answer is written into the
 * response object:
 *   - a channel without IPCF_ASYNC: slave_responded = SLAVE_RESPONDED, which the AP waits
 *     for, and the channel's interrupt if the channel has IPCF_IRQ;
 *   - a channel with IPCF_ASYNC: the response goes into the channel's queue, which the AP
 *     empties in its interrupt handler. The queue is shared by the two sides under a
 *     two-party lock (struct mplock; the AP is party 1, the firmware party 0).
 * The AP marks a response it has read with MASTER_RECEIVED; the object is free again then.
 */
#include "esca_fw.h"

#define RESP_POOL		48
#define FW_RQLOCK_IDX		0
#define AP_RQLOCK_IDX		1

#define SCB_ICSR		REG32(0xE000ED04)
#define ICSR_PENDSVSET		BIT(28)

enum resp_state {
	R_FREE,
	R_PENDING,		/* acknowledged, waiting for its handler */
	R_DONE,			/* answered; the AP has not marked it yet */
	R_QUEUED,		/* in a channel's queue */
};

static struct ipc_resp resp_pool[RESP_POOL] __shared;
static u8 resp_state[RESP_POOL];
static u8 resp_ch[RESP_POOL];
static u32 resp_seq[RESP_POOL];
static u32 seq;
static struct list_head work_list;
static enum post_action post_action;

/* what went wrong, for a debugger */
static struct {
	u32 no_resp;		/* a request found every response object in use */
	u32 bad_channel;
	u32 queue_full;
	u32 reclaimed;		/* an answer the AP never marked was taken back */
} ipc_stats;

static void list_init(struct list_head *h)
{
	h->next = h->prev = h;
}

static void list_add_tail(struct list_head *e, struct list_head *h)
{
	e->next = h;
	e->prev = h->prev;
	h->prev->next = e;
	h->prev = e;
}

static void list_del(struct list_head *e)
{
	e->prev->next = e->next;
	e->next->prev = e->prev;
	e->next = (struct list_head *)ESCA_LIST_POISON1;
	e->prev = (struct list_head *)ESCA_LIST_POISON2;
}

static void mbox_irq_to_ap(u32 ch)
{
	MBOX(MBOX_INTGR0) = BIT(ch) << MBOX_MAX_IRQS;
}

/* Called with interrupts off or from the mailbox handler. */
static struct ipc_resp *resp_alloc(u32 ch)
{
	int found = -1, oldest = -1;

	for (int i = 0; i < RESP_POOL; i++) {
		volatile struct ipc_resp *r = &resp_pool[i];

		if ((resp_state[i] == R_DONE || resp_state[i] == R_QUEUED) &&
		    r->master_received == MASTER_RECEIVED)
			resp_state[i] = R_FREE;
		if (resp_state[i] == R_FREE && found < 0)
			found = i;
		if (resp_state[i] == R_DONE &&
		    (oldest < 0 || (s32)(resp_seq[i] - resp_seq[oldest]) < 0))
			oldest = i;
	}
	if (found < 0 && oldest >= 0) {
		/* the AP gave up on that answer */
		found = oldest;
		ipc_stats.reclaimed++;
	}
	if (found < 0) {
		ipc_stats.no_resp++;
		return NULL;
	}
	resp_state[found] = R_PENDING;
	resp_ch[found] = (u8)ch;
	resp_seq[found] = seq++;
	return &resp_pool[found];
}

static void rq_lock(volatile struct ipc_resp_queue *q)
{
	q->lock.flags[FW_RQLOCK_IDX] = 1;
	barrier_sync();
	q->lock.turn = AP_RQLOCK_IDX;
	barrier_sync();
	while (q->lock.flags[AP_RQLOCK_IDX] && q->lock.turn == AP_RQLOCK_IDX)
		barrier_sync();
}

static void rq_unlock(volatile struct ipc_resp_queue *q)
{
	barrier_sync();
	q->lock.flags[FW_RQLOCK_IDX] = 0;
}

static bool rq_enqueue(struct ipc_resp_queue *q, struct ipc_resp *r)
{
	bool ok = false;

	rq_lock(q);
	if (q->num_entries < q->max_entries) {
		list_add_tail(&r->rq_entry, &q->head);
		q->num_entries++;
		ok = true;
	}
	rq_unlock(q);
	return ok;
}

/*
 * The answer in @r is complete: hand it to the AP the way the channel does it.
 * False if the channel's queue is full; the answer is dropped then.
 */
static bool resp_deliver(struct ipc_resp *r)
{
	u32 idx = (u32)(r - resp_pool);
	u32 ch = resp_ch[idx];
	struct ipc_channel *c = &ipc_channels[ch];
	volatile struct ipc_resp *vr = r;
	u32 flags;

	vr->t_end = rtc_tick();
	vr->slave_responded = SLAVE_RESPONDED;
	barrier_sync();

	if (c->flag & IPCF_ASYNC) {
		bool queued = c->queue && rq_enqueue(c->queue, r);

		flags = irq_save();
		resp_state[idx] = queued ? R_QUEUED : R_FREE;
		if (!queued)
			ipc_stats.queue_full++;
		irq_restore(flags);
		if (queued)
			mbox_irq_to_ap(ch);
		return queued;
	}

	flags = irq_save();
	resp_state[idx] = R_DONE;
	irq_restore(flags);
	if (c->flag & IPCF_IRQ)
		mbox_irq_to_ap(ch);
	return true;
}

/* A message the firmware sends on its own, on a channel with a queue. */
s32 ipc_notify(u32 ch, const u32 *data)
{
	struct ipc_resp *r;
	u32 flags;

	if (ch >= ipc_domains[0].num_channels || !(ipc_channels[ch].flag & IPCF_ASYNC))
		return -EINVAL;

	flags = irq_save();
	r = resp_alloc(ch);
	irq_restore(flags);
	if (!r)
		return -EBUSY;

	for (int i = 0; i < IPC_PAYLOAD_WORDS; i++)
		r->data[i] = data[i];
	r->t_start = rtc_tick();
	r->master_received = 0;
	return resp_deliver(r) ? 0 : -EBUSY;
}

static void handle_request(struct ipc_resp *r)
{
	u32 ch = resp_ch[r - resp_pool];
	struct ipc_channel *c = &ipc_channels[ch];
	struct plugin *p = NULL;
	u32 cmd[IPC_PAYLOAD_WORDS];
	u32 pid = c->dest;
	u32 flags;

	for (int i = 0; i < IPC_PAYLOAD_WORDS; i++)
		cmd[i] = r->data[i];

	/* a channel number above the real ones travels in the command, on channel 0 */
	if (c->flag & IPCF_VIRT)
		pid = vch_dest[(cmd[0] >> VCH_ID_SHIFT) & VCH_ID_MASK];
	if (pid < esca.num_plugins && plugins[pid].is_attached &&
	    plugins[pid].plugin_ops && plugins[pid].plugin_ops->ipc_handler)
		p = &plugins[pid];

	if (p) {
		struct ipc_cmd_info info = { .rx_cmd = (u32)cmd };

		p->plugin_ops->ipc_handler(&info, ch);
	} else {
		cmd[1] = ERR_NOPLUGIN;
	}

	for (int i = 0; i < IPC_PAYLOAD_WORDS; i++)
		r->data[i] = cmd[i];

	flags = irq_save();
	c->pend_req_cnt--;
	irq_restore(flags);

	/*
	 * A request that stops the firmware is the last one it takes: no interrupt from here
	 * on, before the AP sees the answer and may send the next request.
	 */
	if (post_action != POST_NONE) {
		NVIC_ICER0 = ~0U;
		barrier_sync();
	}
	resp_deliver(r);
}

void ipc_request_post_action(enum post_action action)
{
	post_action = action;
}

static void run_post_action(void)
{
	if (post_action == POST_NONE)
		return;

	/* the interrupts are off since the answer went out (handle_request()) */
	NVIC_ICPR0 = ~0U;
	if (post_action == POST_WDT_RESET)
		REG32(PMU_SYSTEM_CONFIGURATION) = PMU_SWRESET_SYSTEM;
	for (;;)
		__asm__ volatile("wfi");
}

/* PendSV: every request the mailbox handler has acknowledged. */
void pendsv_handler(void)
{
	for (;;) {
		struct ipc_resp *r = NULL;
		u32 flags = irq_save();

		if (work_list.next != &work_list) {
			struct list_head *e = work_list.next;

			list_del(e);
			r = (struct ipc_resp *)((u8 *)e - offsetof(struct ipc_resp, list_entry));
		}
		irq_restore(flags);
		if (!r)
			break;
		handle_request(r);
		run_post_action();
	}
}

void mbox_irq_handler(void)
{
	u32 pend = MBOX(MBOX_INTSR1) & (BIT(MBOX_MAX_IRQS) - 1);

	while (pend) {
		u32 ch = (u32)__builtin_ctz(pend);
		struct ipc_resp *r;

		pend &= pend - 1;
		MBOX(MBOX_INTCR1) = BIT(ch);

		/* without an acknowledgement the AP runs into its timeout */
		if (ch >= ipc_domains[0].num_channels) {
			ipc_stats.bad_channel++;
			continue;
		}
		r = resp_alloc(ch);
		if (!r)
			continue;

		for (int i = 0; i < IPC_PAYLOAD_WORDS; i++)
			r->data[i] = MBOX(MBOX_ISSR_FROM_AP + 4 * i);
		r->t_start = rtc_tick();
		r->t_end = 0;
		r->slave_responded = 0;
		r->master_received = 0;
		ipc_channels[ch].pend_req_cnt++;
		list_add_tail(&r->list_entry, &work_list);
		barrier_sync();

		/* the AP polls the last word, then reads the address */
		MBOX(MBOX_ISSR_TO_AP) = (u32)r;
		MBOX(MBOX_ISSR_TO_AP + 12) = IRQ_RESPONDED;
		SCB_ICSR = ICSR_PENDSVSET;
	}
}

void ipc_init(void)
{
	list_init(&work_list);
	for (u32 i = 0; i < ipc_domains[0].num_channels; i++) {
		struct ipc_resp_queue *q = ipc_channels[i].queue;

		if (q)
			list_init(&q->head);
	}
}
