/*
 * Where the AP's driver expects the fields it reads in the firmware's structures. The same
 * list is compiled into the firmware (32-bit, pointers in the structures) and into the
 * kernel module (64-bit, 32-bit offsets in their place), so a change that moves a field for
 * one of them fails to build.
 */
#ifndef ESCA_LAYOUT_CHECK_H
#define ESCA_LAYOUT_CHECK_H

#define ESCA_AT(type, member, off) \
	_Static_assert(__builtin_offsetof(type, member) == (off), #type "." #member)
#define ESCA_SIZE(type, size) \
	_Static_assert(sizeof(type) == (size), "sizeof " #type)

ESCA_AT(struct esca_framework, plugins, 0);
ESCA_AT(struct esca_framework, ipc, 8);
ESCA_AT(struct esca_framework, log_buf_rear, 24);
ESCA_AT(struct esca_framework, log_buf_front, 28);
ESCA_AT(struct esca_framework, log_data, 32);
ESCA_AT(struct esca_framework, log_entry_size, 36);
ESCA_AT(struct esca_framework, log_entry_len, 40);
ESCA_AT(struct esca_framework, info, 45);
ESCA_AT(struct esca_framework, tstamp_info, 104);
ESCA_AT(struct esca_framework, task_profile_running, 112);
ESCA_AT(struct esca_framework, task_info, 116);

ESCA_AT(struct plugin, dbg, 48);
ESCA_SIZE(struct plugin, 56);
ESCA_AT(struct framework_dbg, sec_size, 4);
ESCA_AT(struct framework_dbg, nsec_size, 8);

ESCA_AT(struct ipc, domains, 0);
ESCA_AT(struct ipc_domain, channels, 4);
ESCA_AT(struct ipc_domain, hw, 8);
ESCA_AT(struct ipc_domain, payload_size, 70);
ESCA_SIZE(struct ipc_domain, 72);
ESCA_AT(struct ipc_hw, base_addr, 4);
ESCA_AT(struct ipc_hw, offset_intgr, 8);
ESCA_AT(struct ipc_hw, offset_issr, 28);
ESCA_SIZE(struct ipc_hw, 32);

ESCA_AT(struct ipc_channel, flag, 1);
ESCA_AT(struct ipc_channel, queue, 4);
ESCA_AT(struct ipc_channel, vchs, 8);
ESCA_AT(struct ipc_channel, pend_req_cnt, 12);
ESCA_SIZE(struct ipc_channel, 16);

ESCA_AT(struct ipc_resp_queue, num_entries, 8);
ESCA_AT(struct ipc_resp_queue, max_entries, 12);
ESCA_AT(struct ipc_resp_queue, lock, 16);
ESCA_SIZE(struct ipc_resp_queue, 32);

ESCA_AT(struct ipc_resp, rq_entry, 0);
ESCA_AT(struct ipc_resp, data, 16);
ESCA_AT(struct ipc_resp, t_start, 32);
ESCA_AT(struct ipc_resp, slave_responded, 40);
ESCA_AT(struct ipc_resp, master_received, 44);
ESCA_SIZE(struct ipc_resp, 48);

ESCA_AT(struct task_info, dl_warn_us, 8);
ESCA_AT(struct tstamp_info, esca_time_base, 128);
ESCA_AT(struct tstamp_info, ktime_base, 136);

#endif
