/*
 * "msoc": a reference machine for mobile SoC boot-chain work.
 *
 * The machine is derived from the "virt" machine and reuses its CPUs, GIC, PCIe host,
 * secure memory handling and device tree generation. What it changes:
 *
 *  - the memory map and reset layout follow a mobile SoC (the Exynos 2600, S5E9965, as its
 *    public kernel source and device tree describe it): boot ROM at 0, internal RAM for the
 *    first boot stages at 0x02020000, SoC blocks from 0x1000_0000 with the GICv3, the console
 *    UART, chip ID and PMU_ALIVE at the SoC's addresses, and DRAM at 0x8000_0000;
 *  - it starts in EL3 and has EL2 by default, as a SoC does out of reset;
 *  - the devices that only the virtual platform has (PCIe host, fw_cfg, RTC, the MSI frame)
 *    sit at 0x4000_0000..0x5fff_ffff, a range the SoC leaves empty;
 *  - it adds the SoC blocks that boot software touches before an OS runs: chip ID and the
 *    power management unit (reset cause, the registers that survive a reset, software
 *    reset). Everything else in the SoC's register ranges is "unimplemented": accesses are
 *    logged with "-d unimp" and read as zero instead of faulting.
 *
 * The devices an operating system sees (virtio over PCIe, PL011, generic timer) are still
 * the virt ones; only their addresses differ.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/log.h"
#include "qemu/error-report.h"
#include "qapi/error.h"
#include "hw/arm/virt.h"
#include "hw/arm/machines-qom.h"
#include "hw/acpi/generic_event_device.h"
#include "hw/acpi/memory_hotplug.h"
#include "hw/acpi/pcihp.h"
#include "hw/mem/nvdimm.h"
#include "hw/misc/unimp.h"
#include "system/address-spaces.h"
#include "system/runstate.h"

#define TYPE_MSOC_MACHINE   MACHINE_TYPE_NAME("msoc")
OBJECT_DECLARE_SIMPLE_TYPE(MsocMachineState, MSOC_MACHINE)

/* SoC blocks (Exynos 2600 addresses) */
#define MSOC_SFR0_BASE              0x10000000  /* SoC register ranges: 0x1000_0000..0x3fff_ffff */
#define MSOC_SFR0_SIZE              0x30000000
#define MSOC_SFR1_BASE              0x60000000  /* ... and 0x6000_0000..0x6fff_ffff */
#define MSOC_SFR1_SIZE              0x10000000
#define MSOC_CHIPID_BASE            0x10000000
#define MSOC_CHIPID_SIZE            0x00001000
#define MSOC_PMU_BASE               0x14860000  /* PMU_ALIVE */
#define MSOC_PMU_SIZE               0x00010000

/* chip ID registers */
#define CHIPID_PRO_ID               0x0000
#define CHIPID_PRO_ID_VALUE         0xE9965000  /* Exynos 2600 (S5E9965) */

/*
 * PMU_ALIVE registers. Offsets of the Exynos 2600 where its kernel source gives them
 * (SYSIP_DAT0, the software reset in SYSTEM_CONFIGURATION, INFORM3); RST_STAT and INFORM0
 * at the offsets all Exynos PMUs of the last years share.
 *
 * A register below 0x4000 has two write-only aliases that change one bit without a
 * read-modify-write by the software: writing a bit number to (offset | 0xC000) sets that
 * bit, to (offset | 0x8000) clears it.
 */
#define PMU_SYSIP_DAT0              0x0190      /* reboot mode */
#define PMU_RST_STAT                0x0404
#define PMU_INFORM0                 0x0800
#define PMU_INFORM3                 0x080C
#define PMU_SYSTEM_CONFIGURATION    0x3C00
#define PMU_SWRESET_SYSTEM          (1U << 1)
#define PMU_ALIAS_REG_MASK          0x3FFF
#define PMU_ALIAS_SET               0xC000
#define PMU_ALIAS_CLR               0x8000

#define RST_STAT_SWRESET            (1U << 29)
#define RST_STAT_PIN_RESET          (1U << 16)

struct MsocMachineState {
    VirtMachineState parent;

    MemoryRegion chipid;
    MemoryRegion pmu;
    /*
     * The PMU is in the always-on domain: its registers keep their value over a system
     * reset. They are therefore not touched by the machine's reset.
     */
    uint32_t pmu_regs[MSOC_PMU_SIZE / 4];
};

/*
 * Low memory map. Same indexes as the virt map (include/hw/arm/virt.h).
 *
 *  0x0000_0000  flash0 (16 MiB): boot ROM, the reset vector. Secure only with secure=on.
 *  0x0100_0000  flash1 (16 MiB): boot storage, read by the ROM code.
 *  0x0202_0000  secure RAM (224 MiB): first boot stages and EL3 monitor in the first 2 MiB
 *               (the SoC's internal RAM), the secure OS above. A SoC takes the memory of
 *               its secure OS from DRAM and protects it; here it is a region of its own.
 *  0x1000_0000  SoC register ranges (to 0x3fff_ffff, and 0x6000_0000..0x6fff_ffff).
 *  0x4000_0000  devices of the virt machine that have no SoC counterpart, PCIe MMIO, I/O
 *               and (low) ECAM. The SoC has nothing between 0x4000_0000 and 0x5fff_ffff.
 *  0x8000_0000  DRAM.
 */
static const MemMapEntry msoc_memmap[VIRT_LOWMEMMAP_LAST] = {
    [VIRT_FLASH] =              { 0x00000000, 0x02000000 },
    /* secure RAM up to the SoC registers: firmware (2 MiB) and the secure OS */
    [VIRT_SECURE_MEM] =         { 0x02020000, 0x0dfe0000 },

    /*
     * GICv3 at the SoC's addresses: distributor, ITS, and the redistributors (the SoC has
     * room for its 10 CPUs there). The MSIs of the PCIe host go through a GICv2m frame,
     * which the SoC does not have (machine option msi=gicv2m, the default here, or msi=its).
     */
    [VIRT_CPUPERIPHS] =         { 0x10200000, 0x00200000 },
    [VIRT_GIC_DIST] =           { 0x10200000, 0x00010000 },
    [VIRT_GIC_ITS] =            { 0x10240000, 0x00020000 },
    [VIRT_GIC_REDIST] =         { 0x10260000, 0x00140000 },

    /* console UART at the SoC's address (the IP is a PL011, not the SoC's UART) */
    [VIRT_UART0] =              { 0x10840000, 0x00001000 },
    [VIRT_UART1] =              { 0x11040000, 0x00001000 },

    [VIRT_PLATFORM_BUS] =       { 0x40000000, 0x02000000 },
    [VIRT_RTC] =                { 0x42010000, 0x00001000 },
    [VIRT_FW_CFG] =             { 0x42020000, 0x00000018 },
    [VIRT_GPIO] =               { 0x42030000, 0x00001000 },
    [VIRT_SMMU] =               { 0x42050000, 0x00020000 },
    [VIRT_PCDIMM_ACPI] =        { 0x42070000, MEMORY_HOTPLUG_IO_LEN },
    [VIRT_ACPI_GED] =           { 0x42080000, ACPI_GED_EVT_SEL_LEN },
    [VIRT_NVDIMM_ACPI] =        { 0x42090000, NVDIMM_ACPI_IO_LEN },
    [VIRT_PVTIME] =             { 0x420a0000, 0x00010000 },
    [VIRT_SECURE_GPIO] =        { 0x420b0000, 0x00001000 },
    [VIRT_ACPI_PCIHP] =         { 0x420c0000, ACPI_PCIHP_SIZE },
    [VIRT_MMIO] =               { 0x42100000, 0x00000200 },
    /* ...repeating for a total of NUM_VIRTIO_TRANSPORTS, each of that size */
    [VIRT_GWDT_REFRESH] =       { 0x42200000, 0x00001000 },
    [VIRT_GWDT_CONTROL] =       { 0x42201000, 0x00001000 },
    [VIRT_GIC_V2M] =            { 0x42300000, 0x00001000 },

    [VIRT_PCIE_MMIO] =          { 0x44000000, 0x1aff0000 },
    [VIRT_PCIE_PIO] =           { 0x5eff0000, 0x00010000 },
    [VIRT_PCIE_ECAM] =          { 0x5f000000, 0x01000000 },

    [VIRT_MEM] =                { 0x80000000, 255 * GiB },
};

/*
 * Interrupt numbers (SPIs). The devices of the virt machine keep its numbers, except the
 * ones that sat on numbers the SoC's own blocks use: the SPIs behind the GICv2m frame and
 * the SMMU move up, which leaves 48..175 to the SoC's interrupt numbers.
 */
static const int msoc_irqmap[] = {
    [VIRT_UART0] = 1,
    [VIRT_RTC] = 2,
    [VIRT_PCIE] = 3, /* ... to 6 */
    [VIRT_GPIO] = 7,
    [VIRT_UART1] = 8,
    [VIRT_ACPI_GED] = 9,
    [VIRT_GWDT_WS0] = 10,
    [VIRT_MMIO] = 16, /* ...to 16 + NUM_VIRTIO_TRANSPORTS - 1 */
    [VIRT_PLATFORM_BUS] = 112, /* ...to 112 + PLATFORM_BUS_NUM_IRQS -1 */
    [VIRT_GIC_V2M] = 176, /* ...to 176 + NUM_GICV2M_SPIS - 1 */
    [VIRT_SMMU] = 240,    /* ...to 240 + NUM_SMMU_IRQS - 1 */
};

static uint64_t msoc_chipid_read(void *opaque, hwaddr offset, unsigned size)
{
    switch (offset) {
    case CHIPID_PRO_ID:
        return CHIPID_PRO_ID_VALUE;
    default:
        qemu_log_mask(LOG_UNIMP, "msoc.chipid: read of offset 0x%" HWADDR_PRIx "\n", offset);
        return 0;
    }
}

static void msoc_chipid_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    qemu_log_mask(LOG_GUEST_ERROR, "msoc.chipid: write to offset 0x%" HWADDR_PRIx "\n", offset);
}

static const MemoryRegionOps msoc_chipid_ops = {
    .read = msoc_chipid_read,
    .write = msoc_chipid_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t msoc_pmu_read(void *opaque, hwaddr offset, unsigned size)
{
    MsocMachineState *s = opaque;

    if (offset >= PMU_ALIAS_CLR) {
        /* the set and clear aliases are write only */
        qemu_log_mask(LOG_GUEST_ERROR, "msoc.pmu: read of alias 0x%" HWADDR_PRIx "\n", offset);
        return 0;
    }
    return s->pmu_regs[offset / 4];
}

static void msoc_pmu_reg_write(MsocMachineState *s, hwaddr offset, uint32_t value)
{
    switch (offset) {
    case PMU_RST_STAT:
        /* read only */
        break;
    case PMU_SYSTEM_CONFIGURATION:
        s->pmu_regs[offset / 4] = value & ~PMU_SWRESET_SYSTEM;
        if (value & PMU_SWRESET_SYSTEM) {
            s->pmu_regs[PMU_RST_STAT / 4] = RST_STAT_SWRESET;
            qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
        }
        break;
    default:
        s->pmu_regs[offset / 4] = value;
        break;
    }
}

static void msoc_pmu_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    MsocMachineState *s = opaque;
    hwaddr reg = offset & PMU_ALIAS_REG_MASK & ~3ULL;

    if (offset >= PMU_ALIAS_SET) {
        msoc_pmu_reg_write(s, reg, s->pmu_regs[reg / 4] | (1U << (value & 31)));
    } else if (offset >= PMU_ALIAS_CLR) {
        msoc_pmu_reg_write(s, reg, s->pmu_regs[reg / 4] & ~(1U << (value & 31)));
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

static void (*virt_machine_init)(MachineState *machine);
static const CPUArchIdList *(*virt_possible_cpu_arch_ids)(MachineState *machine);

/*
 * The CPUs of the AP have the affinity values of the SoC's device tree: CPU n is 0x<n>00,
 * the core number in affinity level 1 (virt counts up in level 0).
 */
static const CPUArchIdList *msoc_possible_cpu_arch_ids(MachineState *machine)
{
    virt_possible_cpu_arch_ids(machine);
    for (int n = 0; n < machine->possible_cpus->len; n++) {
        machine->possible_cpus->cpus[n].arch_id = (uint64_t)n << 8;
    }
    return machine->possible_cpus;
}

static void msoc_init(MachineState *machine)
{
    MsocMachineState *s = MSOC_MACHINE(machine);
    VirtMachineState *vms = VIRT_MACHINE(machine);
    MemoryRegion *sysmem = get_system_memory();

    /* The SoC has a GICv3. */
    if (vms->gic_version == VIRT_GIC_VERSION_NOSEL) {
        vms->gic_version = VIRT_GIC_VERSION_3;
    }
    if (vms->gic_version != VIRT_GIC_VERSION_3) {
        error_report("msoc: gic-version must be 3");
        exit(EXIT_FAILURE);
    }
    vms->base_memmap = msoc_memmap;

    virt_machine_init(machine);

    /* Unmodelled blocks of the SoC's register ranges: logged, read as zero. */
    create_unimplemented_device("msoc.sfr0", MSOC_SFR0_BASE, MSOC_SFR0_SIZE);
    create_unimplemented_device("msoc.sfr1", MSOC_SFR1_BASE, MSOC_SFR1_SIZE);

    memory_region_init_io(&s->chipid, OBJECT(machine), &msoc_chipid_ops, s,
                          "msoc.chipid", MSOC_CHIPID_SIZE);
    memory_region_add_subregion(sysmem, MSOC_CHIPID_BASE, &s->chipid);

    memory_region_init_io(&s->pmu, OBJECT(machine), &msoc_pmu_ops, s,
                          "msoc.pmu", MSOC_PMU_SIZE);
    memory_region_add_subregion(sysmem, MSOC_PMU_BASE, &s->pmu);
}

static void msoc_instance_init(Object *obj)
{
    MsocMachineState *s = MSOC_MACHINE(obj);
    VirtMachineState *vms = VIRT_MACHINE(obj);

    /* A SoC leaves reset in EL3, in its boot ROM, and has EL2. */
    vms->secure = true;
    vms->virt = true;

    vms->irqmap = msoc_irqmap;

    /*
     * MSIs of the PCIe host as SPIs through a GICv2m frame, also with a GICv3. With the ITS
     * a boot loader that uses MSIs has to enable LPIs, which cannot be switched off again
     * before the kernel takes over the GIC.
     */
    vms->msi_controller = VIRT_MSI_CTRL_GICV2M;

    /* power-on: the reset pin was the cause */
    s->pmu_regs[PMU_RST_STAT / 4] = RST_STAT_PIN_RESET;
}

static void msoc_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = "Mobile SoC reference machine (virt devices, SoC-style memory map and boot)";
    virt_machine_init = mc->init;
    mc->init = msoc_init;
    virt_possible_cpu_arch_ids = mc->possible_cpu_arch_ids;
    mc->possible_cpu_arch_ids = msoc_possible_cpu_arch_ids;
}

static const TypeInfo msoc_machine_info = {
    .name          = TYPE_MSOC_MACHINE,
    .parent        = TYPE_VIRT_MACHINE,
    .instance_size = sizeof(MsocMachineState),
    .instance_init = msoc_instance_init,
    .class_init    = msoc_class_init,
    .interfaces    = aarch64_machine_interfaces,
};

static void msoc_machine_register(void)
{
    type_register_static(&msoc_machine_info);
}

type_init(msoc_machine_register);
