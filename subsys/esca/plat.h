/*
 * The two layers of the ESCA firmware: same source, different tables and addresses.
 * Built with -DESCA_LAYER_PHY (APM0) or -DESCA_LAYER_APP (ASM).
 *
 * From the Exynos 2600 device tree: size of the SRAM, initdata-base (where the AP looks for
 * struct esca_framework), fvmap_offset, plugin ids and channel numbers.
 * Defined by this model: the size of the part of the SRAM the AP does not take pointers into
 * (SEC_SIZE; for APM0 the device tree's dump node starts 0x7000 into the SRAM, for ASM
 * nothing is known), the address of the mailbox (machine/include/hw/arm/msoc.h), the place of
 * the shared message registers in it.
 */
#ifndef ESCA_PLAT_H
#define ESCA_PLAT_H

#if defined(ESCA_LAYER_PHY)
#define LAYER_NAME		"phy0"
#define SRAM_SIZE		0x57000
#define SEC_SIZE		0x7000
#define INITDATA_BASE		0xE300
#define FVMAP_OFFSET		0x48A00
#define MBOX_BASE		0xA4D50000	/* AP: 0x14D50000 */
#define LOG_ENTRIES		256
#elif defined(ESCA_LAYER_APP)
#define LAYER_NAME		"app"
#define SRAM_SIZE		0x8000
#define SEC_SIZE		0x4000
#define INITDATA_BASE		0x7D00
#define MBOX_BASE		0xA4CB0000	/* AP: 0x14CB0000 */
#define LOG_ENTRIES		64
#else
#error "build with -DESCA_LAYER_PHY or -DESCA_LAYER_APP"
#endif

#define STACK_SIZE		0x1000

/* SoC registers through the window: AP address + 0x90000000 (GREBE_REMAP_OFFSET) */
#define RTC_TICK_ADDR		0xA4900090	/* RTC_0 CURTICCNT, 32.768 kHz */
#define PMU_SYSTEM_CONFIGURATION 0xA4863C00
#define PMU_SWRESET_SYSTEM	(1U << 1)

/* mailbox: the "0" registers interrupt the AP, the "1" registers interrupt this core */
#define MBOX_INTGR0		0x08
#define MBOX_INTCR0		0x0C
#define MBOX_INTMR0		0x10
#define MBOX_INTSR0		0x14
#define MBOX_INTMSR0		0x18
#define MBOX_INTGR1		0x1C
#define MBOX_INTCR1		0x20
#define MBOX_INTMR1		0x24
#define MBOX_INTSR1		0x28
#define MBOX_INTMSR1		0x2C
#define MBOX_ISSR_TO_AP		0x100		/* four words written by the firmware */
#define MBOX_ISSR_FROM_AP	0x110		/* four words written by the AP */
#define MBOX_MAX_IRQS		16
#define MBOX_NVIC_IRQ		0

#define IPC_PAYLOAD_WORDS	4

/*
 * The AP waits for a response for twice this time (in microseconds) before it gives up and
 * resets the system. A core of this model runs on a host thread that can be kept off the CPU
 * for a while when the host is busy, so the value is generous.
 */
#define TASK_DL_WARN_US		250000

#endif
