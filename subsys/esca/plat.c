/*
 * ESCA firmware: the tables of one layer, as the AP's driver walks them from
 * struct esca_framework (at initdata-base of the device tree).
 *
 * From the Exynos 2600: plugin ids, channel numbers and which numbers are real channels
 * (the low ones) or travel in the command on channel 0 (from 16 on).
 * Defined by this model: the kind of each real channel (flag), the plugin behind each
 * number, the length of the queues. Only the framework is there as a plugin; a request for
 * another one is answered with ERR_NOPLUGIN in word 1.
 */
#include "esca_fw.h"
#include <dt-bindings/soc/samsung/s5e9965-esca.h>
#include <dt-bindings/soc/samsung/s5e9965-esca-ipc.h>

#define CH(id)			((id) & 0x7fffffffU)
#define NO_PLUGIN		0xff
#define RQ_ENTRIES		8

static struct framework_dbg framework_dbg __shared = {
	.sec_size = SEC_SIZE,
	.nsec_size = SRAM_SIZE - SEC_SIZE,
};

#define FRAMEWORK_PLUGIN						\
	[PID_FRAMEWORK] = {						\
		.id = PID_FRAMEWORK,					\
		.plugin_ops = &framework_plugin_ops,			\
		.is_attached = 1,					\
		.stay_attached = 1,					\
		.fw_name = "framework",					\
		.dbg = (u32 *)&framework_dbg,				\
	}
#define ABSENT_PLUGIN(pid)	[pid] = { .id = pid }
#define RQ(n)			{ .max_entries = RQ_ENTRIES }

#if defined(ESCA_LAYER_PHY)

#define NUM_PLUGINS		PID_PHY_MAX
#define NUM_CHANNELS		5

struct plugin plugins[NUM_PLUGINS] __shared = {
	FRAMEWORK_PLUGIN,
	ABSENT_PLUGIN(PID_SPMI),
	ABSENT_PLUGIN(PID_FLEXPMU),
	ABSENT_PLUGIN(PID_SCI_INIT),
	ABSENT_PLUGIN(PID_GPADC),
	ABSENT_PLUGIN(PID_MFD),
	ABSENT_PLUGIN(PID_DVFS),
	ABSENT_PLUGIN(PID_DMC),
	ABSENT_PLUGIN(PID_FVP),
};

static struct ipc_resp_queue queues[3] __shared = { RQ(0), RQ(1), RQ(2) };

u8 vch_dest[VCH_ID_MASK + 1] __shared = {
	[0 ... VCH_ID_MASK] = NO_PLUGIN,
	[CH(ESCA_IPC_PHY__FVP_DVFS)] = PID_FVP,
	[CH(ESCA_IPC_PHY__MFD)] = PID_MFD,
	[CH(ESCA_IPC_PHY__RESUME_DVFS)] = PID_DVFS,
	[CH(ESCA_IPC_PHY__FRAMEWORK)] = PID_FRAMEWORK,
	[CH(ESCA_IPC_PHY__SPMI)] = PID_SPMI,
	[CH(ESCA_IPC_PHY__SCI)] = PID_SCI_INIT,
	[CH(ESCA_IPC_PHY__DMC)] = PID_DMC,
	[CH(ESCA_IPC_PHY__ADC)] = PID_GPADC,
};

static struct ipc_vch_info vch_info __shared = {
	.num_chs = VCH_ID_MASK + 1,
	.dest = vch_dest,
};

struct ipc_channel ipc_channels[NUM_CHANNELS] __shared = {
	[CH(ESCA_IPC_PHY__VIRTUAL)] = { .dest = NO_PLUGIN, .flag = IPC_VIRTUAL_CH, .vchs = &vch_info },
	[CH(ESCA_IPC_PHY__FVP_CAL)] = { .dest = PID_FVP, .flag = IPC_IRQSYNC_CH },
	[CH(ESCA_IPC_PHY__NOTI_MIF)] = { .dest = PID_FLEXPMU, .flag = IPC_RESPONLY_CH, .queue = &queues[0] },
	[CH(ESCA_IPC_PHY__NOTI_FS)] = { .dest = PID_DVFS, .flag = IPC_ASYNC_CH, .queue = &queues[1] },
	[CH(ESCA_IPC_PHY__NOTI_DVFS)] = { .dest = PID_DVFS, .flag = IPC_RESPONLY_CH, .queue = &queues[2] },
};

#else /* ESCA_LAYER_APP */

#define NUM_PLUGINS		PID_APP_MAX
#define NUM_CHANNELS		7

struct plugin plugins[NUM_PLUGINS] __shared = {
	FRAMEWORK_PLUGIN,
	ABSENT_PLUGIN(PID_DM),
	ABSENT_PLUGIN(PID_THERMAL),
	ABSENT_PLUGIN(PID_LLC),
	ABSENT_PLUGIN(PID_BCM),
	ABSENT_PLUGIN(PID_WOW),
	ABSENT_PLUGIN(PID_MIF_GOV),
	ABSENT_PLUGIN(PID_NPUTHERM),
};

static struct ipc_resp_queue queues[4] __shared = { RQ(0), RQ(1), RQ(2), RQ(3) };

u8 vch_dest[VCH_ID_MASK + 1] __shared = {
	[0 ... VCH_ID_MASK] = NO_PLUGIN,
	[CH(ESCA_IPC_APP__FRAMEWORK)] = PID_FRAMEWORK,
	[CH(ESCA_IPC_APP__TMU)] = PID_THERMAL,
	[CH(ESCA_IPC_APP__LLC)] = PID_LLC,
	[CH(ESCA_IPC_APP__BCM)] = PID_BCM,
	[CH(ESCA_IPC_APP__WOW)] = PID_WOW,
	[CH(ESCA_IPC_APP__MIF_GOV)] = PID_MIF_GOV,
	[CH(ESCA_IPC_APP__NPU_THERM)] = PID_NPUTHERM,
};

static struct ipc_vch_info vch_info __shared = {
	.num_chs = VCH_ID_MASK + 1,
	.dest = vch_dest,
};

struct ipc_channel ipc_channels[NUM_CHANNELS] __shared = {
	[CH(ESCA_IPC_APP__VIRTUAL)] = { .dest = NO_PLUGIN, .flag = IPC_VIRTUAL_CH, .vchs = &vch_info },
	[CH(ESCA_IPC_APP__DM)] = { .dest = PID_DM, .flag = IPC_IRQSYNC_CH },
	[CH(ESCA_IPC_APP__DM_SYNC)] = { .dest = PID_DM, .flag = IPC_IRQSYNC_CH },
	[CH(ESCA_IPC_APP__NOTI_TMU)] = { .dest = PID_THERMAL, .flag = IPC_RESPONLY_CH, .queue = &queues[0] },
	[CH(ESCA_IPC_APP__DM_REQ)] = { .dest = PID_DM, .flag = IPC_ASYNC_CH, .queue = &queues[1] },
	[CH(ESCA_IPC_APP__NOTI_BCM)] = { .dest = PID_BCM, .flag = IPC_RESPONLY_CH, .queue = &queues[2] },
	[CH(ESCA_IPC_APP__MIF_GOV_NOTI)] = { .dest = PID_MIF_GOV, .flag = IPC_RESPONLY_CH, .queue = &queues[3] },
};

#endif


/*
 * The firmware's own polarity is 1: it is interrupted by the "1" registers and interrupts
 * the AP with the upper half of the "0" registers. The AP's driver turns the polarity round
 * for itself and takes 0x90000000 off the address.
 */
struct ipc_domain ipc_domains[1] __shared = {
	{
		.num_channels = NUM_CHANNELS,
		.channels = ipc_channels,
		.hw = {
			.polarity = 1,
			.max_irqs = MBOX_MAX_IRQS,
			.base_addr = MBOX_BASE,
			.offset_intgr = { MBOX_INTGR0, MBOX_INTGR1 },
			.offset_intcr = { MBOX_INTCR0, MBOX_INTCR1 },
			.offset_intmr = { MBOX_INTMR0, MBOX_INTMR1 },
			.offset_intsr = { MBOX_INTSR0, MBOX_INTSR1 },
			.offset_intmsr = { MBOX_INTMSR0, MBOX_INTMSR1 },
			.offset_issr = { MBOX_ISSR_TO_AP, MBOX_ISSR_FROM_AP },
		},
		.irq_num = MBOX_NVIC_IRQ,
		.payload_size = IPC_PAYLOAD_WORDS,
	},
};

struct ipc ipc __shared = {
	.domains = ipc_domains,
	.num_domains = 1,
};

/* one task per core; the AP reads these only for its task profile file */
static struct esca_task_struct tasks[2] __shared;
static struct esca_task_addr task_addr __shared;
static struct task_info task_info __shared = {
	.num_tasks = 1,
	.dl_warn_us = TASK_DL_WARN_US,
};
static struct tstamp_info tstamp_info __shared;

struct esca_framework esca __attribute__((section(".initdata"), used)) = {
	.plugins = plugins,
	.num_plugins = NUM_PLUGINS,
	.ipc = &ipc,
	.pid_framework = PID_FRAMEWORK,
	.pid_max = NUM_PLUGINS,
	.nvic_max = 32,
	.tstamp_info = &tstamp_info,
	.task_info = &task_info,
};

void plat_init(void)
{
	task_addr.cpu[0] = (u32)&tasks[0];
	task_addr.cpu[1] = (u32)&tasks[1];
	task_info.tasks = (u32)&task_addr;
}
