/*
 * ESCA firmware of the msoc machine (always-on sub-systems APM0 and ASM).
 *
 * Written for this project. What the AP's ESCA v3 driver reads in the SRAM (struct
 * esca_framework and everything it points to) is laid out with the driver's own headers,
 * built here the way a firmware builds them (CONFIG_ESCA_FW): modules/esca/include/soc/
 * samsung/esca/fw_header. A pointer in those structures is an address in the core's memory
 * map, where the SRAM starts at 0, so the AP reads it as an offset into the SRAM.
 */
#ifndef ESCA_FW_H
#define ESCA_FW_H

#define CONFIG_ESCA_FW		1
#define IS_ENABLED(x)		0

struct list_head {
	struct list_head *next, *prev;
};

#include <soc/samsung/esca/fw_header/common.h>
#include <soc/samsung/esca/fw_header/framework_v3.h>
#include <soc/samsung/esca/fw_header/ipc_defs.h>

#include "plat.h"

#define offsetof(t, m)		__builtin_offsetof(t, m)
#define BIT(n)			(1U << (n))

/* data the AP reads or writes: the part of the SRAM its pointer check accepts */
#define __shared		__attribute__((section(".shared"), used))

/* registers of the SoC, seen through the sub-system's window */
#define REG32(addr)		(*(volatile u32 *)(addr))
#define MBOX(off)		REG32(MBOX_BASE + (off))

static inline u32 rtc_tick(void)
{
	return REG32(RTC_TICK_ADDR);
}

static inline void barrier_sync(void)
{
	__asm__ volatile("dsb\n isb" ::: "memory");
}

static inline u32 irq_save(void)
{
	u32 primask;

	__asm__ volatile("mrs %0, primask\n cpsid i" : "=r"(primask) :: "memory");
	return primask;
}

static inline void irq_restore(u32 primask)
{
	__asm__ volatile("msr primask, %0" :: "r"(primask) : "memory");
}

/* system control space of the core */
#define NVIC_ISER0		REG32(0xE000E100)
#define NVIC_ICER0		REG32(0xE000E180)
#define NVIC_ICPR0		REG32(0xE000E280)

/* what a plugin's IPC handler asks the framework to do after the response is out */
enum post_action {
	POST_NONE,
	POST_STOP,		/* stop the firmware: no interrupt is taken any more */
	POST_WDT_RESET,		/* reset the system */
};

/* ipc.c */
void ipc_init(void);
void ipc_work(void);
bool ipc_work_pending(void);
void ipc_request_post_action(enum post_action action);
void mbox_irq_handler(void);
void pendsv_handler(void);
s32 ipc_notify(u32 ch, const u32 *data);

/* framework.c */
void framework_init(void);
void esca_print(u32 id, const char *s, u32 int_data, u32 level);
extern struct plugin_ops framework_plugin_ops;

/* plat.c: the tables of this layer */
extern struct plugin plugins[];
extern struct ipc ipc;
extern struct ipc_domain ipc_domains[];
extern struct ipc_channel ipc_channels[];
extern u8 vch_dest[];
void plat_init(void);

/* lib.c */
void *memset(void *dst, int c, unsigned long n);
void *memcpy(void *dst, const void *src, unsigned long n);

#endif
