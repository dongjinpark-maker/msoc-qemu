// SPDX-License-Identifier: BSD-3-Clause
/*
 * msoc test partition: a small secure partition for an SPMC at S-EL2 (Hafnium).
 *
 * It runs at S-EL1 with one execution context and exercises the FF-A interfaces a normal
 * world client can reach through the partition manager:
 *   - direct requests (commands in testsp_proto.h);
 *   - memory sharing: it retrieves a region the normal world shared, reads and writes it,
 *     and gives it back;
 *   - notifications in both directions.
 *
 * Its console is the partition manager's (FFA_CONSOLE_LOG). It owns no device.
 *
 * Address space: stage 1 maps the first GiB one to one as secure memory (the partition's
 * own 1 MiB is in it; stage 2 of the partition manager limits what is really there). A
 * retrieved region is non-secure memory: the partition manager maps it at its physical
 * address in the non-secure half of the partition's address space, which stage 1 selects
 * with the NS bit. Each GiB that holds a part of the region gets an NS block mapping while
 * the region is held.
 */
#include "testsp_proto.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long u64;
typedef long s64;

#define FFA_ERROR			0x84000060U
#define FFA_SUCCESS_32			0x84000061U
#define FFA_RX_RELEASE			0x84000065U
#define FFA_RXTX_MAP_64			0xC4000066U
#define FFA_ID_GET			0x84000069U
#define FFA_MSG_WAIT			0x8400006BU
#define FFA_RUN				0x8400006DU
#define FFA_MSG_SEND_DIRECT_REQ_32	0x8400006FU
#define FFA_MSG_SEND_DIRECT_REQ_64	0xC400006FU
#define FFA_MSG_SEND_DIRECT_RESP_32	0x84000070U
#define FFA_MSG_SEND_DIRECT_RESP_64	0xC4000070U
#define FFA_MEM_RETRIEVE_REQ_32		0x84000074U
#define FFA_MEM_RETRIEVE_RESP		0x84000075U
#define FFA_MEM_RELINQUISH		0x84000076U
#define FFA_NOTIFICATION_BIND		0x8400007FU
#define FFA_NOTIFICATION_SET		0x84000081U
#define FFA_NOTIFICATION_GET		0x84000082U
#define FFA_CONSOLE_LOG_64		0xC400008AU

#define FFA_NOTIFICATION_FROM_SP	(1U << 0)
#define FFA_NOTIFICATION_FROM_VM	(1U << 1)

/* Hafnium's calls for the virtual interrupts of a partition (hvc) */
#define HF_INTERRUPT_ENABLE		0xff03
#define HF_INTERRUPT_GET		0xff04
#define HF_INVALID_INTID		0xffffffffU
#define HF_NOTIFICATION_PENDING_INTID	5

#define PAGE_SIZE			4096UL
#define GIB_SHIFT			30

struct ffa_regs {
	u64 x[8];
};

void ffa_smc(struct ffa_regs *r);
void hf_hvc(struct ffa_regs *r);

/* FF-A 1.1 memory transaction descriptor and what hangs off it */
struct ffa_mem_region {
	u16 sender;
	u16 attributes;
	u32 flags;
	u64 handle;
	u64 tag;
	u32 ep_mem_size;	/* size of one endpoint descriptor */
	u32 ep_count;
	u32 ep_mem_offset;	/* from the start of this descriptor */
	u8 reserved[12];
};

struct ffa_mem_access {
	u16 receiver;
	u8 permissions;
	u8 flags;
	u32 composite_off;	/* from the start of the transaction descriptor */
	u64 reserved;
};

struct ffa_addr_range {
	u64 address;
	u32 pages;
	u32 reserved;
};

struct ffa_composite {
	u32 total_pages;
	u32 range_count;
	u64 reserved;
	struct ffa_addr_range range[];
};

struct ffa_mem_relinquish {
	u64 handle;
	u32 flags;
	u32 endpoint_count;
	u16 endpoint[1];
};

#define FFA_MEM_PERM_RW			(2U << 0)

/* message buffers shared with the partition manager: it reads tx_buf and writes rx_buf */
static u8 tx_buf[PAGE_SIZE] __attribute__((aligned(4096)));
static u8 rx_buf[PAGE_SIZE] __attribute__((aligned(4096)));

/* stage 1, level 1: 512 entries of 1 GiB */
static u64 l1_table[512] __attribute__((aligned(4096)));

#define PTE_BLOCK		(1UL << 0)
#define PTE_NS			(1UL << 5)
#define PTE_SH_INNER		(3UL << 8)
#define PTE_AF			(1UL << 10)
#define PTE_PXN			(1UL << 53)
#define PTE_UXN			(1UL << 54)

static u16 own_id;
static u64 requests;

#define MAX_RANGES		8
static struct {
	int held;
	u64 handle;
	u32 range_count;
	struct ffa_addr_range range[MAX_RANGES];
} region;

static u64 notif_bound;		/* notifications the normal world may send */
static u64 notif_from_vm;	/* received since the last TESTSP_CMD_NOTIF_STATE */
static u64 notif_runs;
static u64 notif_interrupts;

#define read_sysreg(r) ({ u64 v_; __asm__ volatile("mrs %0, " #r : "=r"(v_)); v_; })
#define write_sysreg(v, r) do { u64 v_ = (v); __asm__ volatile("msr " #r ", %0" : : "r"(v_)); } while (0)

/* the compiler may call these two for structure assignments and initialisers */
void *memset(void *p, int c, u64 n)
{
	u8 *b = p;

	while (n--)
		*b++ = (u8)c;
	return p;
}

void *memcpy(void *d, const void *s, u64 n)
{
	u8 *a = d;
	const u8 *b = s;

	while (n--)
		*a++ = *b++;
	return d;
}

static void console_write(const char *s, u64 len)
{
	while (len) {
		struct ffa_regs r = { { FFA_CONSOLE_LOG_64 } };
		u64 n = len > 48 ? 48 : len, i;

		for (i = 0; i < n; i++)
			r.x[2 + i / 8] |= (u64)(u8)s[i] << (8 * (i % 8));
		r.x[1] = n;
		ffa_smc(&r);
		s += n;
		len -= n;
	}
}

static void print(const char *s)
{
	u64 n = 0;

	while (s[n])
		n++;
	console_write(s, n);
}

static void print_hex(u64 v)
{
	char b[18] = "0x";
	int i;

	for (i = 0; i < 16; i++) {
		u32 d = (v >> (60 - 4 * i)) & 0xf;

		b[2 + i] = d < 10 ? '0' + d : 'a' + d - 10;
	}
	console_write(b, 18);
}

void fault_report(u64 esr, u64 elr, u64 far)
{
	print("msoc test partition: exception, esr ");
	print_hex(esr);
	print(" elr ");
	print_hex(elr);
	print(" far ");
	print_hex(far);
	print("\n");
}

/* status of an FF-A call that answers FFA_SUCCESS or FFA_ERROR */
static s64 ffa_status(const struct ffa_regs *r)
{
	if ((u32)r->x[0] == FFA_SUCCESS_32)
		return 0;
	if ((u32)r->x[0] == FFA_ERROR)
		return (int)r->x[2];
	return TESTSP_ERR_STATE;
}

static void tlb_flush(void)
{
	__asm__ volatile("dsb ishst\n tlbi vmalle1\n dsb ish\n isb");
}

static void mmu_init(void)
{
	u64 parange = read_sysreg(id_aa64mmfr0_el1) & 0xf;
	u64 sctlr;

	if (parange > 5)
		parange = 5;
	/* first GiB, secure, read/write/execute: the partition itself */
	l1_table[0] = PTE_AF | PTE_SH_INNER | PTE_BLOCK;

	write_sysreg(0xffUL, mair_el1);			/* index 0: normal memory, write-back */
	write_sysreg((parange << 32) |			/* IPS */
		     (1UL << 23) |			/* no walks through TTBR1 */
		     (3UL << 12) | (1UL << 10) | (1UL << 8) |	/* inner shareable, write-back */
		     25UL,				/* 39-bit addresses, 4 KiB granule */
		     tcr_el1);
	write_sysreg((u64)l1_table, ttbr0_el1);
	tlb_flush();
	sctlr = read_sysreg(sctlr_el1);
	sctlr &= ~(1UL << 19);				/* writable memory stays executable */
	sctlr |= (1UL << 0) | (1UL << 2) | (1UL << 12);	/* MMU, data and instruction caches */
	write_sysreg(sctlr, sctlr_el1);
	__asm__ volatile("isb");
}

/* NS block mappings for every GiB the held region touches, or none of them */
static void region_map(int map)
{
	u32 i;

	for (i = 0; i < region.range_count; i++) {
		u64 first = region.range[i].address >> GIB_SHIFT;
		u64 last = (region.range[i].address + region.range[i].pages * PAGE_SIZE - 1) >> GIB_SHIFT;
		u64 g;

		for (g = first; g <= last; g++)
			l1_table[g] = map ? (g << GIB_SHIFT) | PTE_UXN | PTE_PXN | PTE_AF |
					    PTE_SH_INNER | PTE_NS | PTE_BLOCK : 0;
	}
	tlb_flush();
}

static s64 mem_retrieve(u16 sender, u64 handle, u64 *out)
{
	struct ffa_mem_region *req = (struct ffa_mem_region *)tx_buf;
	struct ffa_mem_access *acc = (struct ffa_mem_access *)(tx_buf + sizeof(*req));
	const struct ffa_mem_region *resp = (const struct ffa_mem_region *)rx_buf;
	const struct ffa_mem_access *racc;
	const struct ffa_composite *comp;
	struct ffa_regs r = { { FFA_MEM_RETRIEVE_REQ_32, sizeof(*req) + sizeof(*acc),
				sizeof(*req) + sizeof(*acc) } };
	s64 status = 0;
	u32 i;

	if (region.held)
		return TESTSP_ERR_STATE;

	/*
	 * Ask for the region as its owner offered it, mapped read/write. Whether it may be
	 * executed is not the receiver's to say for shared memory: it is never executable.
	 */
	memset(tx_buf, 0, sizeof(*req) + sizeof(*acc));
	req->sender = sender;
	req->handle = handle;
	req->ep_mem_size = sizeof(*acc);
	req->ep_count = 1;
	req->ep_mem_offset = sizeof(*req);
	acc->receiver = own_id;
	acc->permissions = FFA_MEM_PERM_RW;
	ffa_smc(&r);
	if ((u32)r.x[0] != FFA_MEM_RETRIEVE_RESP)
		return ffa_status(&r);

	/* the description of the region is now in rx_buf, which is ours until released */
	racc = (const struct ffa_mem_access *)(rx_buf + resp->ep_mem_offset);
	comp = (const struct ffa_composite *)(rx_buf + racc->composite_off);
	if (r.x[1] != r.x[2] ||			/* description continues in further fragments */
	    comp->range_count == 0 || comp->range_count > MAX_RANGES)
		status = TESTSP_ERR_LAYOUT;
	for (i = 0; !status && i < comp->range_count; i++) {
		/* the first GiB is the partition's own; addresses must fit stage 1 */
		if (comp->range[i].address >> GIB_SHIFT == 0 ||
		    (comp->range[i].address + comp->range[i].pages * PAGE_SIZE - 1) >> 39)
			status = TESTSP_ERR_LAYOUT;
		region.range[i] = comp->range[i];
	}
	region.range_count = status ? 0 : comp->range_count;
	region.handle = handle;
	out[0] = comp->total_pages;
	out[1] = comp->range_count;
	out[2] = comp->range[0].address;

	r = (struct ffa_regs){ { FFA_RX_RELEASE } };
	ffa_smc(&r);

	region.held = 1;
	if (status) {
		/* the partition manager has mapped it: hand it back */
		struct ffa_mem_relinquish *rel = (struct ffa_mem_relinquish *)tx_buf;

		memset(tx_buf, 0, sizeof(*rel));
		rel->handle = handle;
		rel->endpoint_count = 1;
		rel->endpoint[0] = own_id;
		r = (struct ffa_regs){ { FFA_MEM_RELINQUISH } };
		ffa_smc(&r);
		region.held = 0;
		return status;
	}
	region_map(1);
	return 0;
}

static s64 mem_sum_fill(u64 seed, u64 *out)
{
	u64 sum = 0, n = 0, k;
	u32 i;

	if (!region.held)
		return TESTSP_ERR_STATE;
	for (i = 0; i < region.range_count; i++) {
		volatile u8 *p = (volatile u8 *)region.range[i].address;
		u64 len = region.range[i].pages * PAGE_SIZE;

		for (k = 0; k < len; k++, n++) {
			sum += p[k];
			p[k] = TESTSP_FILL_BYTE(seed, n);
		}
	}
	out[0] = sum;
	out[1] = n;
	return 0;
}

static s64 mem_relinquish(void)
{
	struct ffa_mem_relinquish *rel = (struct ffa_mem_relinquish *)tx_buf;
	struct ffa_regs r = { { FFA_MEM_RELINQUISH } };
	s64 status;

	if (!region.held)
		return TESTSP_ERR_STATE;
	region_map(0);
	memset(tx_buf, 0, sizeof(*rel));
	rel->handle = region.handle;
	rel->endpoint_count = 1;
	rel->endpoint[0] = own_id;
	ffa_smc(&r);
	status = ffa_status(&r);
	if (status)
		region_map(1);		/* still ours */
	else
		region.held = 0;
	return status;
}

/* take over what the partition manager holds for this partition */
static void notif_collect(void)
{
	struct ffa_regs r = { { FFA_NOTIFICATION_GET, own_id,
				FFA_NOTIFICATION_FROM_SP | FFA_NOTIFICATION_FROM_VM } };

	ffa_smc(&r);
	if ((u32)r.x[0] == FFA_SUCCESS_32)
		notif_from_vm |= (r.x[4] & 0xffffffffUL) | (r.x[5] << 32);
}

static s64 notif_bind(u16 sender, u64 bitmap)
{
	struct ffa_regs r = { { FFA_NOTIFICATION_BIND, ((u64)sender << 16) | own_id, 0 } };
	s64 status;

	bitmap &= ~notif_bound;
	if (!bitmap)
		return 0;
	r.x[3] = bitmap & 0xffffffffUL;
	r.x[4] = bitmap >> 32;
	ffa_smc(&r);
	status = ffa_status(&r);
	if (!status)
		notif_bound |= bitmap;
	return status;
}

static s64 notif_set(u16 receiver, u64 bitmap)
{
	struct ffa_regs r = { { FFA_NOTIFICATION_SET, ((u64)own_id << 16) | receiver, 0,
				bitmap & 0xffffffffUL, bitmap >> 32 } };

	ffa_smc(&r);
	return ffa_status(&r);
}

/*
 * The partition manager signals pending notifications with a virtual interrupt when it
 * next runs the partition. Interrupts are open only in irq_window().
 */
void irq_handler(void)
{
	for (;;) {
		struct ffa_regs r = { { HF_INTERRUPT_GET } };

		hf_hvc(&r);
		if ((u32)r.x[0] == HF_INVALID_INTID)
			break;
		if ((u32)r.x[0] == HF_NOTIFICATION_PENDING_INTID) {
			notif_interrupts++;
			notif_collect();
		}
	}
}

static void irq_window(void)
{
	__asm__ volatile("msr daifclr, #2\n isb\n msr daifset, #2\n isb");
}

/* r: the request as delivered; on return, the response to send */
static void request(struct ffa_regs *r)
{
	int wide = (u32)r->x[0] == FFA_MSG_SEND_DIRECT_REQ_64;
	u16 sender = (r->x[1] >> 16) & 0xffff;
	u64 cmd = r->x[3], arg = r->x[4];
	u64 out[4] = { 0, 0, 0, 0 };
	s64 status = 0;

	if (!wide) {
		cmd &= 0xffffffffUL;
		arg &= 0xffffffffUL;
	}
	requests++;
	switch (cmd) {
	case TESTSP_CMD_ECHO:
		out[0] = arg + 1;
		out[1] = requests;
		break;
	case TESTSP_CMD_MEM_RETRIEVE:
		status = mem_retrieve(sender, arg, out);
		break;
	case TESTSP_CMD_MEM_SUM_FILL:
		status = mem_sum_fill(arg, out);
		break;
	case TESTSP_CMD_MEM_RELINQUISH:
		status = mem_relinquish();
		break;
	case TESTSP_CMD_NOTIF_BIND:
		status = notif_bind(sender, arg);
		break;
	case TESTSP_CMD_NOTIF_STATE:
		notif_collect();
		out[0] = notif_from_vm;
		out[1] = notif_runs;
		out[2] = notif_interrupts;
		notif_from_vm = 0;
		notif_runs = 0;
		notif_interrupts = 0;
		break;
	case TESTSP_CMD_NOTIF_SET:
		status = notif_set(sender, arg);
		break;
	default:
		status = TESTSP_ERR_COMMAND;
		break;
	}
	r->x[0] = wide ? FFA_MSG_SEND_DIRECT_RESP_64 : FFA_MSG_SEND_DIRECT_RESP_32;
	r->x[1] = ((u64)own_id << 16) | sender;
	r->x[2] = 0;
	r->x[3] = (u64)status;
	r->x[4] = out[0];
	r->x[5] = out[1];
	r->x[6] = out[2];
	r->x[7] = out[3];
}

void main(void)
{
	struct ffa_regs r;

	mmu_init();

	r = (struct ffa_regs){ { FFA_ID_GET } };
	ffa_smc(&r);
	own_id = (u16)r.x[2];

	r = (struct ffa_regs){ { FFA_RXTX_MAP_64, (u64)tx_buf, (u64)rx_buf, 1 } };
	ffa_smc(&r);
	if (ffa_status(&r))
		print("msoc test partition: no message buffers, memory sharing will fail\n");

	r = (struct ffa_regs){ { HF_INTERRUPT_ENABLE, HF_NOTIFICATION_PENDING_INTID, 1, 0 } };
	hf_hvc(&r);

	print("msoc test partition: waiting for messages\n");

	/* every call below returns with the next thing the partition manager has for us */
	r = (struct ffa_regs){ { FFA_MSG_WAIT } };
	ffa_smc(&r);
	for (;;) {
		irq_window();
		switch ((u32)r.x[0]) {
		case FFA_MSG_SEND_DIRECT_REQ_32:
		case FFA_MSG_SEND_DIRECT_REQ_64:
			request(&r);
			break;
		case FFA_RUN:
			/* the normal world gave us time to look at our notifications */
			notif_runs++;
			notif_collect();
			r = (struct ffa_regs){ { FFA_MSG_WAIT } };
			break;
		default:
			r = (struct ffa_regs){ { FFA_MSG_WAIT } };
			break;
		}
		ffa_smc(&r);
	}
}
