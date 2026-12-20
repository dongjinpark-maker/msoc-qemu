/*
 * ESCA firmware: the framework itself as plugin 0, and the log.
 *
 * Commands on the FRAMEWORK channel (bits of the first word, as the AP's driver sends them):
 *   bit 23 TEST      loopback: the words come back; this firmware adds the number of the
 *                    request in word 2 and the RTC tick in word 3
 *   bit 22 STOP      answer, then stop taking interrupts (the AP sends it before a reboot)
 *   bit 24 / bit 25  task profiling on / off: only the flag the AP reads is kept
 *   bit 27 STOP_WDT  answer, then reset the system. The real firmware lets its watchdog
 *                    expire; this model has no APM watchdog and asks the PMU for the reset.
 * Bit 27 is also part of the 3-bit id field (bits 28:26) that a TEST carries, so TEST is
 * looked at first.
 *
 * Defined by this model, for tests: a TEST whose word 1 is TEST_NOTIFY makes the firmware
 * send a message of its own on the queued channel named in word 2 (word 3 comes back in it).
 * A TEST whose word 1 is TEST_BURN keeps the core busy for the number of loop rounds in
 * word 2 and answers with the RTC ticks that took in word 1: a measure of the core's speed.
 */
#include "esca_fw.h"
#include <dt-bindings/soc/samsung/s5e9965-esca.h>

#define FW_VERSION		"msoc-esca-v3 1.0 " LAYER_NAME
#define IPC_TASK_PROF_START	24
#define IPC_TASK_PROF_END	25
#define TEST_NOTIFY		0x4e4f5449	/* "NOTI" */
#define TEST_BURN		0x4255524e	/* "BURN" */

struct log_entry {
	u32 tick;
	char str[8];
	u32 val;
};

static struct log_entry log_buf[LOG_ENTRIES] __shared;
static volatile u32 log_front __shared;		/* next entry the firmware writes */
static volatile u32 log_rear __shared;		/* next entry the AP reads */

static u32 test_count;

void esca_print(u32 id, const char *s, u32 int_data, u32 level)
{
	u32 flags = irq_save();
	u32 front = log_front;
	struct log_entry *e = &log_buf[front];
	int i = 0;

	(void)id;
	(void)level;
	e->tick = rtc_tick();
	for (; i < 8 && s[i]; i++)
		e->str[i] = s[i];
	for (; i < 8; i++)
		e->str[i] = 0;
	e->val = int_data;
	barrier_sync();
	log_front = front + 1 == LOG_ENTRIES ? 0 : front + 1;
	irq_restore(flags);
}

static s32 framework_ipc_handler(struct ipc_cmd_info *info, u32 ch)
{
	u32 *cmd = (u32 *)info->rx_cmd;

	(void)ch;
	if (cmd[0] & BIT(IPC_PRTC_TEST)) {
		if (cmd[1] == TEST_NOTIFY) {
			u32 noti[IPC_PAYLOAD_WORDS] = { TEST_NOTIFY, cmd[3], test_count, rtc_tick() };

			cmd[1] = (u32)ipc_notify(cmd[2], noti);
		} else if (cmd[1] == TEST_BURN) {
			u32 start = rtc_tick();

			for (volatile u32 n = cmd[2]; n; n--)
				;
			cmd[1] = rtc_tick() - start;
		}
		cmd[2] = ++test_count;
		cmd[3] = rtc_tick();
	} else if (cmd[0] & BIT(IPC_PRTC_STOP)) {
		ESCA_PRINT(PID_FRAMEWORK, "STOP", cmd[0]);
		ipc_request_post_action(POST_STOP);
	} else if (cmd[0] & BIT(IPC_TASK_PROF_START)) {
		esca.task_profile_running = true;
	} else if (cmd[0] & BIT(IPC_TASK_PROF_END)) {
		esca.task_profile_running = false;
	} else if (cmd[0] & BIT(IPC_PRTC_STOP_WDT)) {
		ESCA_PRINT_ERR(PID_FRAMEWORK, "WDTRST", cmd[0]);
		ipc_request_post_action(POST_WDT_RESET);
	} else {
		cmd[1] = ERR_REJECTED;
	}
	return 0;
}

struct plugin_ops framework_plugin_ops = {
	.ipc_handler = framework_ipc_handler,
	.info = { .build_version = FW_VERSION, .build_time = __DATE__ " " __TIME__ },
};

void framework_init(void)
{
	esca.log_buf_rear = (u32)&log_rear;
	esca.log_buf_front = (u32)&log_front;
	esca.log_data = (u32)log_buf;
	esca.log_entry_size = sizeof(struct log_entry);
	esca.log_entry_len = LOG_ENTRIES;
	esca.info = framework_plugin_ops.info;

	ESCA_PRINT(PID_FRAMEWORK, "BOOT", SRAM_SIZE);
}
