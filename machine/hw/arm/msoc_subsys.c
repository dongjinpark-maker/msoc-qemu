/*
 * msoc-subsys: a sub-system of the SoC with Cortex-M cores of its own, and the group of
 * always-on sub-systems of the msoc machine (see include/hw/arm/msoc.h).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/log.h"
#include "qemu/main-loop.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "hw/arm/msoc.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "target/arm/cpu.h"
#include "target/arm/internals.h"

/*
 * Cores.
 *
 * A core is out of reset while the sub-system is powered and its run line is high. Releasing
 * it resets the CPU, which then reads its stack pointer and entry point from the vector table
 * at address 0 of the sub-system's map, that is from what the AP has put into the SRAM.
 */
static uint64_t msoc_subsys_cpu_id(MsocSubsysState *s, unsigned cpu)
{
    return s->mp_affinity_base + cpu;
}

/* what the lines ask for */
static bool msoc_subsys_cpu_running(MsocSubsysState *s, unsigned cpu)
{
    return cpu < s->num_cpus && s->powered && s->run[cpu];
}

bool msoc_subsys_cpu_is_on(MsocSubsysState *s, unsigned cpu)
{
    return cpu < s->num_cpus && s->armv7m[cpu].cpu->power_state == PSCI_ON;
}

/*
 * Runs on the core's own thread: bring the core to what its lines ask for now. A core that
 * is released starts from reset with a reset interrupt controller, as a core does whose
 * reset input was asserted; QEMU resets the NVIC only with the whole machine. Interrupt
 * lines are level lines: one that is still asserted is pending again after the reset.
 */
static void msoc_subsys_cpu_sync(CPUState *cs, run_on_cpu_data data)
{
    struct MsocSubsysCore *core = data.host_ptr;
    MsocSubsysState *s = core->s;
    ARMv7MState *armv7m = &s->armv7m[core->index];
    ARMCPU *cpu = ARM_CPU(cs);

    assert(bql_locked());
    if (!msoc_subsys_cpu_running(s, core->index)) {
        if (cpu->power_state != PSCI_OFF) {
            arm_set_cpu_power_state(cpu, PSCI_OFF);
            cs->halted = 1;
            cs->exception_index = EXCP_HLT;
        }
        return;
    }
    if (!s->reset_req[core->index]) {
        return;
    }
    s->reset_req[core->index] = false;

    device_cold_reset(DEVICE(&armv7m->nvic));
    for (int bank = 0; bank < M_REG_NUM_BANKS; bank++) {
        if (DEVICE(&armv7m->systick[bank])->realized) {
            device_cold_reset(DEVICE(&armv7m->systick[bank]));
        }
    }
    cpu_reset(cs);
    cs->halted = 0;
    arm_set_cpu_power_state(cpu, PSCI_ON);
    for (unsigned n = 0; n < s->num_irq; n++) {
        if (extract64(s->irq_level, n, 1)) {
            qemu_set_irq(qdev_get_gpio_in(DEVICE(armv7m), n), 1);
        }
    }
}

static void msoc_subsys_update_cpu(MsocSubsysState *s, unsigned cpu, bool was_running)
{
    bool running = msoc_subsys_cpu_running(s, cpu);

    if (running == was_running) {
        return;
    }
    if (running) {
        s->reset_req[cpu] = true;
    }
    async_run_on_cpu(CPU(s->armv7m[cpu].cpu), msoc_subsys_cpu_sync,
                     RUN_ON_CPU_HOST_PTR(&s->core[cpu]));
}

static void msoc_subsys_set_run(void *opaque, int n, int level)
{
    MsocSubsysState *s = opaque;
    bool was_running;

    if (n >= s->num_cpus) {
        return;
    }
    was_running = msoc_subsys_cpu_running(s, n);
    s->run[n] = level;
    msoc_subsys_update_cpu(s, n, was_running);
}

static void msoc_subsys_set_power(void *opaque, int n, int level)
{
    MsocSubsysState *s = opaque;
    bool was_running[MSOC_SUBSYS_MAX_CPUS];

    if (s->powered == !!level) {
        return;
    }
    for (unsigned i = 0; i < s->num_cpus; i++) {
        was_running[i] = msoc_subsys_cpu_running(s, i);
    }
    s->powered = level;
    for (unsigned i = 0; i < s->num_cpus; i++) {
        msoc_subsys_update_cpu(s, i, was_running[i]);
    }
    if (!level && !s->sram_retention) {
        /* power is gone: so is the content of a memory without retention */
        memset(memory_region_get_ram_ptr(&s->sram), 0, s->sram_size);
        memory_region_set_dirty(&s->sram, 0, s->sram_size);
    }
}

/* An interrupt line into the sub-system reaches the NVIC of each of its cores. */
static void msoc_subsys_set_irq(void *opaque, int n, int level)
{
    MsocSubsysState *s = opaque;

    s->irq_level = deposit64(s->irq_level, n, 1, !!level);
    for (unsigned i = 0; i < s->num_cpus; i++) {
        qemu_set_irq(qdev_get_gpio_in(DEVICE(&s->armv7m[i]), n), level);
    }
}

void msoc_subsys_add_window(MsocSubsysState *s, hwaddr base, hwaddr size, hwaddr target)
{
    MsocSubsysWindow *w;

    assert(!DEVICE(s)->realized && s->num_windows < MSOC_SUBSYS_MAX_WINDOWS);
    w = &s->window[s->num_windows++];
    w->base = base;
    w->size = size;
    w->target = target;
}

static void msoc_subsys_reset_hold(Object *obj, ResetType type)
{
    MsocSubsysState *s = MSOC_SUBSYS(obj);

    /*
     * A system reset puts every core back into reset. QEMU does not reset an M-profile CPU
     * with the machine unless the board asks for it (armv7m_load_kernel() does), so the
     * cores are stopped here; a released core is reset in msoc_subsys_cpu_sync().
     */
    s->powered = true;
    s->irq_level = 0;
    for (unsigned i = 0; i < s->num_cpus; i++) {
        s->run[i] = false;
        s->reset_req[i] = false;
        async_run_on_cpu(CPU(s->armv7m[i].cpu), msoc_subsys_cpu_sync,
                         RUN_ON_CPU_HOST_PTR(&s->core[i]));
    }
}

static void msoc_subsys_realize(DeviceState *dev, Error **errp)
{
    MsocSubsysState *s = MSOC_SUBSYS(dev);
    Object *obj = OBJECT(dev);
    const char *id = object_get_canonical_path_component(obj);
    g_autofree char *sram_name = NULL;

    if (strcmp(s->backend, "model") != 0) {
        error_setg(errp, "msoc-subsys %s: backend \"%s\" does not exist (only \"model\")",
                   id, s->backend);
        return;
    }
    if (s->num_irq > 64) {
        error_setg(errp, "msoc-subsys %s: num-irq must be 64 at most", id);
        return;
    }
    if (s->num_cpus < 1 || s->num_cpus > MSOC_SUBSYS_MAX_CPUS) {
        error_setg(errp, "msoc-subsys %s: num-cpus must be 1..%d", id, MSOC_SUBSYS_MAX_CPUS);
        return;
    }
    if (!s->sysmem) {
        error_setg(errp, "msoc-subsys %s: the sysmem link is not set", id);
        return;
    }
    if (!clock_has_source(s->cpuclk)) {
        error_setg(errp, "msoc-subsys %s: cpuclk is not connected", id);
        return;
    }

    /* the sub-system's memory map: SRAM at 0, then the windows */
    memory_region_init(&s->mem, obj, "map", UINT64_C(1) << 32);
    /* a RAM region is registered under its name, which has to differ between sub-systems */
    sram_name = g_strdup_printf("msoc.%s.sram", id);
    if (!memory_region_init_ram(&s->sram, obj, sram_name, s->sram_size, errp)) {
        return;
    }
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->sram);
    memory_region_init_alias(&s->sram_alias, obj, "sram-in-map", &s->sram, 0, s->sram_size);
    memory_region_add_subregion(&s->mem, 0, &s->sram_alias);
    for (unsigned i = 0; i < s->num_windows; i++) {
        MsocSubsysWindow *w = &s->window[i];
        g_autofree char *name = g_strdup_printf("window%u", i);

        memory_region_init_alias(&w->alias, obj, name, s->sysmem, w->target, w->size);
        memory_region_add_subregion(&s->mem, w->base, &w->alias);
    }

    /* the cores, in a cluster of their own: they are another kind of CPU than the AP's */
    qdev_prop_set_uint32(DEVICE(&s->cluster), "cluster-id", s->cluster_id);
    for (unsigned i = 0; i < s->num_cpus; i++) {
        g_autofree char *cpu_name = g_strdup_printf("armv7m%u", i);
        g_autofree char *name = g_strdup_printf("cpu%u-map", i);
        DeviceState *armv7m;

        /* created here, not in instance_init: only num-cpus of them exist */
        object_initialize_child(OBJECT(&s->cluster), cpu_name, &s->armv7m[i], TYPE_ARMV7M);
        armv7m = DEVICE(&s->armv7m[i]);
        memory_region_init_alias(&s->cpu_mem[i], obj, name, &s->mem, 0, UINT64_C(1) << 32);
        qdev_prop_set_string(armv7m, "cpu-type", s->cpu_type);
        qdev_prop_set_uint32(armv7m, "num-irq", s->num_irq);
        qdev_prop_set_bit(armv7m, "start-powered-off", true);
        qdev_connect_clock_in(armv7m, "cpuclk", s->cpuclk);
        object_property_set_link(OBJECT(armv7m), "memory", OBJECT(&s->cpu_mem[i]),
                                 &error_abort);
        if (!sysbus_realize(SYS_BUS_DEVICE(armv7m), errp)) {
            return;
        }
        /* an id that no CPU of the AP has */
        s->armv7m[i].cpu->mp_affinity = msoc_subsys_cpu_id(s, i);
        s->core[i].s = s;
        s->core[i].index = i;
        cpu_set_speed_shift(CPU(s->armv7m[i].cpu), s->speed_shift);
    }
    if (!qdev_realize(DEVICE(&s->cluster), NULL, errp)) {
        return;
    }

    qdev_init_gpio_in_named(dev, msoc_subsys_set_irq, "irq", s->num_irq);
    qdev_init_gpio_in_named(dev, msoc_subsys_set_run, "cpu-run", s->num_cpus);
    qdev_init_gpio_in_named(dev, msoc_subsys_set_power, "power", 1);
    s->powered = true;
}

static void msoc_subsys_init(Object *obj)
{
    MsocSubsysState *s = MSOC_SUBSYS(obj);

    object_initialize_child(obj, "cluster", &s->cluster, TYPE_CPU_CLUSTER);
    s->cpuclk = qdev_init_clock_in(DEVICE(obj), "cpuclk", NULL, NULL, 0);
}

static const Property msoc_subsys_properties[] = {
    DEFINE_PROP_STRING("cpu-type", MsocSubsysState, cpu_type),
    DEFINE_PROP_STRING("backend", MsocSubsysState, backend),
    DEFINE_PROP_UINT32("num-cpus", MsocSubsysState, num_cpus, 1),
    DEFINE_PROP_UINT8("speed-shift", MsocSubsysState, speed_shift, 0),
    DEFINE_PROP_UINT32("cluster-id", MsocSubsysState, cluster_id, 1),
    DEFINE_PROP_UINT32("num-irq", MsocSubsysState, num_irq, 64),
    DEFINE_PROP_UINT64("sram-size", MsocSubsysState, sram_size, 64 * KiB),
    DEFINE_PROP_UINT64("mp-affinity-base", MsocSubsysState, mp_affinity_base, 0),
    DEFINE_PROP_BOOL("sram-retention", MsocSubsysState, sram_retention, false),
    DEFINE_PROP_LINK("sysmem", MsocSubsysState, sysmem, TYPE_MEMORY_REGION, MemoryRegion *),
};

static void msoc_subsys_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->realize = msoc_subsys_realize;
    /* created by the machine only */
    dc->user_creatable = false;
    rc->phases.hold = msoc_subsys_reset_hold;
    device_class_set_props(dc, msoc_subsys_properties);
}

static const TypeInfo msoc_subsys_types[] = {
    {
        .name          = TYPE_MSOC_SUBSYS,
        .parent        = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(MsocSubsysState),
        .instance_init = msoc_subsys_init,
        .class_init    = msoc_subsys_class_init,
    },
};

DEFINE_TYPES(msoc_subsys_types)

/*
 * The always-on sub-systems of the SoC, as the Exynos 2600 has them (device tree and kernel
 * source of the Galaxy S26, s5e9965-esca.dtsi):
 *
 *   APM0  two cores, SRAM 0x0203_B000 (0x57000)   "PHY layer" of the power management firmware
 *   ASM   one core,  SRAM 0x0209_2000 (0x8000)    "APP layer"
 *
 * each with a mailbox to the AP (interrupts 61 and 62 of the AP's GIC), and the tick counter
 * of the always-on RTC that the firmware and the kernel use as a common time stamp.
 *
 * What that source does not give, and how it is filled in here:
 *  - the kind of core: Cortex-M55 (the source shows an NVIC, SysTick and MPU; the SoC's
 *    sensor hub is a Cortex-M55);
 *  - the addresses of the two mailboxes, which the kernel gets from the firmware at run time:
 *    those of the Exynos 2500 device tree (0x13D50000, 0x13CB0000) moved by the distance
 *    between the always-on blocks of the two SoCs (0x0100_0000);
 *  - the memory map inside a sub-system: SRAM at 0, and the SoC's registers where the kernel's
 *    fvmap.c says the firmware sees them (AP address + 0x9000_0000 for 0x1000_0000..0x3fff_ffff,
 *    AP address - 0x2000_0000 for 0x6000_0000..0x6fff_ffff);
 *  - the interrupt number of the mailbox in the NVIC (0), the speed step of the cores
 *    (512 MHz: an eighth of full speed, and the frequency of their clock) and the registers
 *    that release the cores (msoc_pmu.c).
 */
#define ALIVE_CPU_TYPE          ARM_CPU_TYPE_NAME("cortex-m55")

uint64_t msoc_speed_step_hz(unsigned shift)
{
    static const uint64_t hz[MSOC_SPEED_STEPS] = {
        4000000000ULL, 2000000000ULL, 1000000000ULL, 512000000, 256000000, 128000000,
        64000000, 32000000,
    };

    return hz[MIN(shift, MSOC_SPEED_STEPS - 1)];
}
/* ids for the power control calls; no AP CPU has affinity level 3 set */
#define ALIVE_MP_AFFINITY_BASE  0xa100000000ULL

static uint64_t msoc_tick_read(void *opaque, hwaddr offset, unsigned size)
{
    if (offset == MSOC_RTC0_CURTICCNT) {
        return (uint32_t)(qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) / MSOC_RTC0_TICK_NS);
    }
    qemu_log_mask(LOG_UNIMP, "msoc.rtc0: read of offset 0x%" HWADDR_PRIx "\n", offset);
    return 0;
}

static void msoc_tick_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    qemu_log_mask(LOG_UNIMP, "msoc.rtc0: write to offset 0x%" HWADDR_PRIx "\n", offset);
}

static const MemoryRegionOps msoc_tick_ops = {
    .read = msoc_tick_read,
    .write = msoc_tick_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void msoc_alive_subsys(MsocAlive *a, MsocSubsysState *s, Object *owner,
                              const char *name, unsigned num_cpus, unsigned cluster_id,
                              unsigned id_base, hwaddr sram_base, uint64_t sram_size,
                              MemoryRegion *sysmem, MemoryRegion *secure_mem,
                              MemoryRegion *secure_alias, MsocPmuState *pmu,
                              unsigned first_run_line)
{
    DeviceState *dev;
    MemoryRegion *sram;

    object_initialize_child(owner, name, s, TYPE_MSOC_SUBSYS);
    dev = DEVICE(s);
    qdev_prop_set_string(dev, "cpu-type", ALIVE_CPU_TYPE);
    qdev_prop_set_string(dev, "backend", "model");
    qdev_prop_set_uint32(dev, "num-cpus", num_cpus);
    qdev_prop_set_uint8(dev, "speed-shift", a->speed_shift);
    qdev_prop_set_uint32(dev, "cluster-id", cluster_id);
    qdev_prop_set_uint64(dev, "sram-size", sram_size);
    qdev_prop_set_uint64(dev, "mp-affinity-base", ALIVE_MP_AFFINITY_BASE + id_base);
    /* always-on domain: the memory keeps its content */
    qdev_prop_set_bit(dev, "sram-retention", true);
    object_property_set_link(OBJECT(s), "sysmem", OBJECT(sysmem), &error_abort);
    qdev_connect_clock_in(dev, "cpuclk", a->cpuclk);
    msoc_subsys_add_window(s, 0xa0000000, 0x30000000, 0x10000000);
    msoc_subsys_add_window(s, 0x40000000, 0x10000000, 0x60000000);
    sysbus_realize(SYS_BUS_DEVICE(s), &error_fatal);

    /* the SRAM in the AP's view, in both worlds */
    sram = sysbus_mmio_get_region(SYS_BUS_DEVICE(s), 0);
    memory_region_add_subregion_overlap(sysmem, sram_base, sram, 1);
    if (secure_mem) {
        g_autofree char *alias_name = g_strdup_printf("%s-sram-secure", name);

        memory_region_init_alias(secure_alias, owner, alias_name, sram, 0, sram_size);
        memory_region_add_subregion_overlap(secure_mem, sram_base, secure_alias, 1);
    }

    for (unsigned i = 0; i < num_cpus; i++) {
        msoc_pmu_connect_core(pmu, first_run_line + i, s, i);
    }
}

static void msoc_alive_mailbox(MsocMailboxState *m, Object *owner, const char *name,
                               hwaddr base, MemoryRegion *sysmem, qemu_irq ap_irq,
                               MsocSubsysState *subsys)
{
    object_initialize_child(owner, name, m, TYPE_MSOC_MAILBOX);
    sysbus_realize(SYS_BUS_DEVICE(m), &error_fatal);
    memory_region_add_subregion(sysmem, base, sysbus_mmio_get_region(SYS_BUS_DEVICE(m), 0));
    if (ap_irq) {
        sysbus_connect_irq(SYS_BUS_DEVICE(m), 0, ap_irq);
    }
    sysbus_connect_irq(SYS_BUS_DEVICE(m), 1,
                       qdev_get_gpio_in_named(DEVICE(subsys), "irq",
                                              MSOC_SUBSYS_IRQ_MAILBOX_AP));
}

void msoc_alive_create(MsocAlive *a, Object *owner, MemoryRegion *sysmem,
                       MemoryRegion *secure_mem, MsocPmuState *pmu,
                       qemu_irq irq_apm0, qemu_irq irq_asm)
{
    a->cpuclk = clock_new(owner, "ALIVE_CPUCLK");
    a->speed_shift = MIN(a->speed_shift, MSOC_SPEED_STEPS - 1);
    clock_set_hz(a->cpuclk, msoc_speed_step_hz(a->speed_shift));

    msoc_alive_subsys(a, &a->apm0, owner, "apm0", 2, 1, 0,
                      MSOC_APM0_SRAM_BASE, MSOC_APM0_SRAM_SIZE, sysmem, secure_mem,
                      &a->sram_secure_alias[0], pmu, 0);
    msoc_alive_subsys(a, &a->asm_, owner, "asm", 1, 2, 2,
                      MSOC_ASM_SRAM_BASE, MSOC_ASM_SRAM_SIZE, sysmem, secure_mem,
                      &a->sram_secure_alias[1], pmu, 2);

    msoc_alive_mailbox(&a->mbox_apm0, owner, "mbox-ap2apm", MSOC_MBOX_AP2APM_BASE, sysmem,
                       irq_apm0, &a->apm0);
    msoc_alive_mailbox(&a->mbox_asm, owner, "mbox-ap2asm", MSOC_MBOX_AP2ASM_BASE, sysmem,
                       irq_asm, &a->asm_);

    memory_region_init_io(&a->tick, owner, &msoc_tick_ops, a, "msoc.rtc0", MSOC_RTC0_SIZE);
    memory_region_add_subregion(sysmem, MSOC_RTC0_BASE, &a->tick);
}
