/*
 * Devices of the "msoc" machine (machine/hw/arm in the project, linked into hw/arm of QEMU
 * by scripts/src_fetch.sh).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_MSOC_H
#define HW_ARM_MSOC_H

#include "hw/core/sysbus.h"
#include "hw/core/clock.h"
#include "hw/arm/armv7m.h"
#include "hw/cpu/cluster.h"
#include "qom/object.h"

/*
 * msoc-mailbox: the mailbox block the SoC uses between the AP and a sub-system. One block
 * has two interrupt groups; a side raises interrupts for the other side in "its" group and
 * handles the pending bits of the other group:
 *
 *   0x00 MCUCTL
 *   0x08 INTGR0  w: set bits in INTSR0     0x1c INTGR1  w: set bits in INTSR1
 *   0x0c INTCR0  w: clear bits in INTSR0   0x20 INTCR1  w: clear bits in INTSR1
 *   0x10 INTMR0  1 = masked                0x24 INTMR1
 *   0x14 INTSR0  pending                   0x28 INTSR1
 *   0x18 INTMSR0 INTSR0 & ~INTMR0          0x2c INTMSR1
 *   issr-offset + 4n  ISSRn, shared registers that carry data
 *
 * Output interrupt 0 is high while INTMSR0 is not zero, output 1 while INTMSR1 is not zero.
 * In the SoC's drivers the AP writes INTGR1 (bits 15:0) and is interrupted by bits 31:16 of
 * INTSR0, so output 0 goes to the AP's GIC and output 1 to the sub-system.
 */
#define TYPE_MSOC_MAILBOX "msoc-mailbox"
OBJECT_DECLARE_SIMPLE_TYPE(MsocMailboxState, MSOC_MAILBOX)

#define MSOC_MAILBOX_SIZE       0x1000
#define MSOC_MAILBOX_MAX_ISSR   64

struct MsocMailboxState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq[2];
    uint32_t issr_offset;
    uint32_t num_issr;

    uint32_t mcuctl;
    uint32_t intsr[2];
    uint32_t intmr[2];
    uint32_t issr[MSOC_MAILBOX_MAX_ISSR];
};

/*
 * msoc-subsys: a sub-system of the SoC with its own Cortex-M cores.
 *
 * What is inside: the cores (their NVIC and SysTick), a memory map of its own with the
 * sub-system's SRAM at address 0, and windows from that map into the SoC's memory map (the
 * address mapper of the sub-system). What crosses its boundary, and nothing else:
 *
 *   - the SRAM as a memory region, which the machine also maps into the AP's view
 *     (sysbus mmio 0);
 *   - the windows, aliases of ranges of the "sysmem" link;
 *   - interrupt lines into the cores (gpio inputs "irq");
 *   - one run line per core (gpio inputs "cpu-run": high releases the core from reset,
 *     low holds it in reset) and one power line for the whole sub-system (gpio input
 *     "power"), driven by the PMU;
 *   - the clock of the cores (clock input "cpuclk").
 *
 * The "backend" property names what answers behind that boundary. Only "model" (this
 * device) exists; the property is the place where a link to an external simulator would be
 * selected.
 */
#define TYPE_MSOC_SUBSYS "msoc-subsys"
OBJECT_DECLARE_SIMPLE_TYPE(MsocSubsysState, MSOC_SUBSYS)

#define MSOC_SUBSYS_MAX_CPUS    2
#define MSOC_SUBSYS_MAX_WINDOWS 8

typedef struct MsocSubsysWindow {
    hwaddr base;        /* in the sub-system's map */
    hwaddr size;
    hwaddr target;      /* in the SoC's map */
    MemoryRegion alias;
} MsocSubsysWindow;

struct MsocSubsysState {
    SysBusDevice parent_obj;

    /* properties */
    char *cpu_type;
    char *backend;
    uint32_t num_cpus;
    uint32_t cluster_id;
    uint32_t num_irq;
    uint64_t sram_size;
    uint64_t mp_affinity_base;
    bool sram_retention;
    MemoryRegion *sysmem;

    CPUClusterState cluster;
    ARMv7MState armv7m[MSOC_SUBSYS_MAX_CPUS];
    MemoryRegion mem;                           /* the sub-system's memory map */
    MemoryRegion cpu_mem[MSOC_SUBSYS_MAX_CPUS]; /* that map, once per core */
    MemoryRegion sram;
    MemoryRegion sram_alias;                    /* the SRAM at address 0 of the map */
    MsocSubsysWindow window[MSOC_SUBSYS_MAX_WINDOWS];
    unsigned num_windows;
    Clock *cpuclk;

    /* state of the lines */
    bool powered;
    bool run[MSOC_SUBSYS_MAX_CPUS];
    uint8_t speed_shift;                        /* property: speed step of the cores */
    uint64_t irq_level;                         /* interrupt lines into the sub-system */
    /* a core that leaves reset starts from its reset state, its NVIC included */
    bool reset_req[MSOC_SUBSYS_MAX_CPUS];
    struct MsocSubsysCore {
        struct MsocSubsysState *s;
        unsigned index;
    } core[MSOC_SUBSYS_MAX_CPUS];
};

/* Before realize: a window of the sub-system's map onto the SoC's map. */
void msoc_subsys_add_window(MsocSubsysState *s, hwaddr base, hwaddr size, hwaddr target);
/*
 * Whether core @cpu is running now. A change of its run or power line takes effect when
 * the core's thread has acted on it, which is a little later than the change of the line.
 */
bool msoc_subsys_cpu_is_on(MsocSubsysState *s, unsigned cpu);

/*
 * msoc-pmu: PMU_ALIVE, the power management unit in the always-on domain. Its registers keep
 * their value over a system reset. Gpio outputs "cpu-run" and "power" go to the sub-systems.
 */
#define TYPE_MSOC_PMU "msoc-pmu"
OBJECT_DECLARE_SIMPLE_TYPE(MsocPmuState, MSOC_PMU)

#define MSOC_PMU_SIZE           0x00010000
#define MSOC_PMU_NUM_RUN_LINES  3       /* APM0 core 0, APM0 core 1, ASM core 0 */

struct MsocPmuState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq cpu_run[MSOC_PMU_NUM_RUN_LINES];
    /* the core behind each run line, asked for the status register */
    MsocSubsysState *run_subsys[MSOC_PMU_NUM_RUN_LINES];
    unsigned run_cpu[MSOC_PMU_NUM_RUN_LINES];
    uint32_t regs[MSOC_PMU_SIZE / 4];
};

/* Connect run line @line of the PMU to core @cpu of @subsys. */
void msoc_pmu_connect_core(MsocPmuState *s, unsigned line, MsocSubsysState *subsys,
                           unsigned cpu);

/* PMU_ALIVE registers (see machine/hw/arm/msoc_pmu.c for where each offset comes from) */
#define MSOC_PMU_OM_STAT                0x0000  /* boot storage, set by the machine */
#define MSOC_OM_STAT_FLASH              0
#define MSOC_OM_STAT_UFS                1
#define MSOC_PMU_SYSIP_DAT0             0x0190
#define MSOC_PMU_RST_STAT               0x0404
#define MSOC_PMU_INFORM0                0x0800
#define MSOC_PMU_INFORM3                0x080C
#define MSOC_PMU_APM0_CPU0_CONFIGURATION 0x3500
#define MSOC_PMU_APM0_CPU1_CONFIGURATION 0x3540
#define MSOC_PMU_ASM_CPU0_CONFIGURATION  0x3580
#define MSOC_PMU_CPU_STATUS_OFFSET       0x4    /* <core>_CPU_STATUS follows CONFIGURATION */
#define MSOC_PMU_SYSTEM_CONFIGURATION   0x3C00
#define MSOC_PMU_SWRESET_SYSTEM         (1U << 1)

#define MSOC_RST_STAT_SWRESET           (1U << 29)
#define MSOC_RST_STAT_PIN_RESET         (1U << 16)

/*
 * The always-on sub-systems of the SoC (APM0 with two cores, ASM with one), their mailboxes
 * to the AP and the tick counter, as one group that both the msoc machine and the
 * sub-system test machine create.
 */
typedef struct MsocAlive {
    MsocSubsysState apm0;
    MsocSubsysState asm_;
    MsocMailboxState mbox_apm0;
    MsocMailboxState mbox_asm;
    MemoryRegion tick;
    MemoryRegion sram_secure_alias[2];
    Clock *cpuclk;
    /* speed step of the cores, set before msoc_alive_create() */
    uint8_t speed_shift;
} MsocAlive;

/*
 * Speed steps of this model: full speed is called 4 GHz, and step n runs a core at
 * 1 / 2^n of it (QEMU patch 0012). The names of the steps: 4 GHz, 2 GHz, 1 GHz, 512 MHz,
 * 256 MHz, 128 MHz, 64 MHz, 32 MHz. The cores of the always-on sub-systems run at step 3.
 */
#define MSOC_SPEED_STEPS            8
#define MSOC_ALIVE_SPEED_SHIFT      3       /* 512 MHz */
uint64_t msoc_speed_step_hz(unsigned shift);

/* addresses in the AP's view (Exynos 2600; see msoc_subsys.c for the source of each) */
#define MSOC_APM0_SRAM_BASE     0x0203B000
#define MSOC_APM0_SRAM_SIZE     0x00057000
#define MSOC_ASM_SRAM_BASE      0x02092000
#define MSOC_ASM_SRAM_SIZE      0x00008000
#define MSOC_MBOX_AP2ASM_BASE   0x14CB0000
#define MSOC_MBOX_AP2APM_BASE   0x14D50000
#define MSOC_RTC0_BASE          0x14900000
#define MSOC_RTC0_SIZE          0x00001000
#define MSOC_RTC0_CURTICCNT     0x0090
#define MSOC_RTC0_TICK_NS       30517   /* 32.768 kHz */
#define MSOC_SPI_MAILBOX_APM12AP 61
#define MSOC_SPI_MAILBOX_ASM2AP  62
/* interrupt number of the AP mailbox in the NVIC of a sub-system (this model's choice) */
#define MSOC_SUBSYS_IRQ_MAILBOX_AP 0
#define MSOC_ALIVE_NUM_CPUS     3

/*
 * @owner:      the machine
 * @sysmem:     the SoC's memory map (non-secure view); the windows of the sub-systems show it
 * @secure_mem: the secure view if it is a separate container, or NULL
 * @pmu:        its "cpu-run" outputs are connected to the cores
 * @irq_apm0, @irq_asm: the AP's interrupt inputs for the two mailboxes (may be NULL)
 */
void msoc_alive_create(MsocAlive *a, Object *owner, MemoryRegion *sysmem,
                       MemoryRegion *secure_mem, MsocPmuState *pmu,
                       qemu_irq irq_apm0, qemu_irq irq_asm);

#endif
