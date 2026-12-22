/*
 * msoc-pmu: PMU_ALIVE of the msoc machine (see include/hw/arm/msoc.h).
 *
 * The block is in the always-on domain: its registers keep their value over a system reset
 * (reset cause, INFORM registers, reboot mode), so this device has no reset of them. The one
 * exception is the run control of the sub-system cores: a system reset puts those cores back
 * into reset.
 *
 * Where the offsets come from:
 *  - SYSIP_DAT0 (reboot mode), SYSTEM_CONFIGURATION with the software reset bit, INFORM3: the
 *    Exynos 2600 kernel source and device tree (exynos-reboot node, s2se912_rtc.c);
 *  - OM_STAT, RST_STAT, INFORM0: the offsets Exynos PMUs have shared for years (0x0000,
 *    0x0404, 0x0800). OM_STAT shows the operating mode pins, by which the boot ROM knows
 *    the storage to boot from; its values here are this model's;
 *  - the set and clear aliases: exynos-pmu-if.c and pmucal_rae.c of that source. Writing a
 *    bit number to (offset | 0xC000) sets that bit of the register below 0x4000, writing it to
 *    (offset | 0x8000) clears it;
 *  - <core>_CPU_CONFIGURATION / <core>_CPU_STATUS of the always-on sub-systems: defined by
 *    this model. The SoC's source shows the pattern for another sub-system
 *    (CHUB_CPU_CONFIGURATION, bit 0 releases the core, the status register follows it) but
 *    not the registers of the APM cores, which its boot firmware uses. Bit 0 of
 *    CONFIGURATION: 1 = the core runs, 0 = held in reset. Bit 0 of STATUS shows what the
 *    core is doing now; it follows CONFIGURATION with a delay, so software waits for it.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/arm/msoc.h"
#include "hw/core/irq.h"
#include "system/runstate.h"

#define PMU_ALIAS_REG_MASK      0x3FFF
#define PMU_ALIAS_SET           0xC000
#define PMU_ALIAS_CLR           0x8000

static const hwaddr run_reg[MSOC_PMU_NUM_RUN_LINES] = {
    MSOC_PMU_APM0_CPU0_CONFIGURATION,
    MSOC_PMU_APM0_CPU1_CONFIGURATION,
    MSOC_PMU_ASM_CPU0_CONFIGURATION,
};

static int msoc_pmu_run_line(hwaddr offset)
{
    for (int i = 0; i < MSOC_PMU_NUM_RUN_LINES; i++) {
        if (offset == run_reg[i]) {
            return i;
        }
    }
    return -1;
}

static void msoc_pmu_set_run(MsocPmuState *s, int line, bool run)
{
    s->regs[run_reg[line] / 4] = run;
    qemu_set_irq(s->cpu_run[line], run);
}

void msoc_pmu_connect_core(MsocPmuState *s, unsigned line, MsocSubsysState *subsys,
                           unsigned cpu)
{
    assert(line < MSOC_PMU_NUM_RUN_LINES);
    s->run_subsys[line] = subsys;
    s->run_cpu[line] = cpu;
    qdev_connect_gpio_out_named(DEVICE(s), "cpu-run", line,
                                qdev_get_gpio_in_named(DEVICE(subsys), "cpu-run", cpu));
}

static uint64_t msoc_pmu_read(void *opaque, hwaddr offset, unsigned size)
{
    MsocPmuState *s = opaque;

    if (offset >= PMU_ALIAS_CLR) {
        /* the set and clear aliases are write only */
        qemu_log_mask(LOG_GUEST_ERROR, "msoc-pmu: read of alias 0x%" HWADDR_PRIx "\n", offset);
        return 0;
    }
    for (int i = 0; i < MSOC_PMU_NUM_RUN_LINES; i++) {
        if (offset == run_reg[i] + MSOC_PMU_CPU_STATUS_OFFSET) {
            return s->run_subsys[i] &&
                   msoc_subsys_cpu_is_on(s->run_subsys[i], s->run_cpu[i]);
        }
    }
    return s->regs[offset / 4];
}

static void msoc_pmu_reg_write(MsocPmuState *s, hwaddr offset, uint32_t value)
{
    int line = msoc_pmu_run_line(offset);

    if (line >= 0) {
        msoc_pmu_set_run(s, line, value & 1);
        return;
    }
    for (int i = 0; i < MSOC_PMU_NUM_RUN_LINES; i++) {
        if (offset == run_reg[i] + MSOC_PMU_CPU_STATUS_OFFSET) {
            return;     /* read only */
        }
    }
    switch (offset) {
    case MSOC_PMU_OM_STAT:
    case MSOC_PMU_RST_STAT:
        /* read only */
        break;
    case MSOC_PMU_SYSTEM_CONFIGURATION:
        s->regs[offset / 4] = value & ~MSOC_PMU_SWRESET_SYSTEM;
        if (value & MSOC_PMU_SWRESET_SYSTEM) {
            s->regs[MSOC_PMU_RST_STAT / 4] = MSOC_RST_STAT_SWRESET;
            qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
        }
        break;
    default:
        s->regs[offset / 4] = value;
        break;
    }
}

static void msoc_pmu_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    MsocPmuState *s = opaque;
    hwaddr reg = offset & PMU_ALIAS_REG_MASK;

    if (offset >= PMU_ALIAS_SET) {
        msoc_pmu_reg_write(s, reg, s->regs[reg / 4] | (1U << (value & 31)));
    } else if (offset >= PMU_ALIAS_CLR) {
        msoc_pmu_reg_write(s, reg, s->regs[reg / 4] & ~(1U << (value & 31)));
    } else {
        msoc_pmu_reg_write(s, offset, value);
    }
}

static const MemoryRegionOps msoc_pmu_ops = {
    .read = msoc_pmu_read,
    .write = msoc_pmu_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

/* A system reset: the sub-system cores go back into reset, everything else is kept. */
static void msoc_pmu_reset_hold(Object *obj, ResetType type)
{
    MsocPmuState *s = MSOC_PMU(obj);

    for (int i = 0; i < MSOC_PMU_NUM_RUN_LINES; i++) {
        msoc_pmu_set_run(s, i, false);
    }
}

static void msoc_pmu_init(Object *obj)
{
    MsocPmuState *s = MSOC_PMU(obj);

    memory_region_init_io(&s->iomem, obj, &msoc_pmu_ops, s, "msoc-pmu", MSOC_PMU_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    qdev_init_gpio_out_named(DEVICE(obj), s->cpu_run, "cpu-run", MSOC_PMU_NUM_RUN_LINES);

    /* power-on: the reset pin was the cause */
    s->regs[MSOC_PMU_RST_STAT / 4] = MSOC_RST_STAT_PIN_RESET;
}

static void msoc_pmu_class_init(ObjectClass *oc, const void *data)
{
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    rc->phases.hold = msoc_pmu_reset_hold;
}

static const TypeInfo msoc_pmu_types[] = {
    {
        .name          = TYPE_MSOC_PMU,
        .parent        = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(MsocPmuState),
        .instance_init = msoc_pmu_init,
        .class_init    = msoc_pmu_class_init,
    },
};

DEFINE_TYPES(msoc_pmu_types)
