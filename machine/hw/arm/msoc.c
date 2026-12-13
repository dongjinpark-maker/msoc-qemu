/*
 * "msoc": a reference machine for mobile SoC boot-chain work.
 *
 * The machine is derived from the "virt" machine and reuses its CPUs, GIC, PCIe host,
 * secure memory handling and device tree generation. What it changes:
 *
 *  - the memory map and reset layout follow a mobile SoC (the public Exynos850 values):
 *    boot ROM at 0, internal RAM for the first boot stages at 0x02020000, peripherals in
 *    the 0x1000_0000 window with the GIC and the console UART at the SoC's addresses, and
 *    DRAM at 0x8000_0000;
 *  - it starts in EL3 and has EL2 by default, as a SoC does out of reset;
 *  - the interrupt controller is a GICv3 at the addresses of a GICv3 SoC of the same family
 *    (public gs101 device tree) unless gic-version=2 asks for the GIC-400 of the Exynos850;
 *  - it adds the SoC blocks that boot software touches before an OS runs: chip ID and the
 *    power management unit (reset cause, the registers that survive a reset, software
 *    reset). Everything else in the peripheral window is "unimplemented": accesses are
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

/* SoC blocks (Exynos850 addresses) */
#define MSOC_SFR_BASE               0x10000000
#define MSOC_SFR_SIZE               0x04000000
#define MSOC_CHIPID_BASE            0x10000000
#define MSOC_CHIPID_SIZE            0x00001000
#define MSOC_PMU_BASE               0x11860000
#define MSOC_PMU_SIZE               0x00010000

/* chip ID registers */
#define CHIPID_PRO_ID               0x0000
#define CHIPID_PRO_ID_VALUE         0xE3830000  /* Exynos850 (S5E3830) */

/* PMU registers */
#define PMU_RST_STAT                0x0404
#define PMU_INFORM0                 0x0800
#define PMU_INFORM3                 0x080C
#define PMU_SYSIP_DAT0              0x0810      /* reboot mode */
#define PMU_SYSTEM_CONFIGURATION    0x3A00
#define PMU_SWRESET_SYSTEM          (1U << 1)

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
 *  0x1000_0000  SoC peripheral window (64 MiB). The table is the GICv2 variant.
 *  0x1c00_0000  devices of the virt machine that have no SoC counterpart.
 *  0x2000_0000  PCIe MMIO, I/O and (low) ECAM.
 *  0x8000_0000  DRAM.
 */
static const MemMapEntry msoc_memmap_gicv2[VIRT_LOWMEMMAP_LAST] = {
    [VIRT_FLASH] =              { 0x00000000, 0x02000000 },
    /* secure RAM up to the peripheral window: firmware (2 MiB) and the secure OS */
    [VIRT_SECURE_MEM] =         { 0x02020000, 0x0dfe0000 },

    /* GIC-400 at the SoC's addresses */
    [VIRT_CPUPERIPHS] =         { 0x12a00000, 0x00020000 },
    [VIRT_GIC_DIST] =           { 0x12a01000, 0x00001000 },
    [VIRT_GIC_CPU] =            { 0x12a02000, 0x00002000 },
    [VIRT_GIC_HYP] =            { 0x12a04000, 0x00002000 },
    [VIRT_GIC_VCPU] =           { 0x12a06000, 0x00002000 },
    [VIRT_GIC_V2M] =            { 0x12a20000, 0x00001000 },
    /* not used by a GICv2 */
    [VIRT_GIC_ITS] =            { 0x12a80000, 0x00020000 },
    [VIRT_GIC_REDIST] =         { 0x12b00000, 0x00400000 },

    /* console UART at the SoC's address (the IP is a PL011, not the SoC's UART) */
    [VIRT_UART0] =              { 0x13820000, 0x00001000 },
    [VIRT_UART1] =              { 0x13830000, 0x00001000 },

    [VIRT_PLATFORM_BUS] =       { 0x1c000000, 0x02000000 },
    [VIRT_RTC] =                { 0x1e010000, 0x00001000 },
    [VIRT_FW_CFG] =             { 0x1e020000, 0x00000018 },
    [VIRT_GPIO] =               { 0x1e030000, 0x00001000 },
    [VIRT_SMMU] =               { 0x1e050000, 0x00020000 },
    [VIRT_PCDIMM_ACPI] =        { 0x1e070000, MEMORY_HOTPLUG_IO_LEN },
    [VIRT_ACPI_GED] =           { 0x1e080000, ACPI_GED_EVT_SEL_LEN },
    [VIRT_NVDIMM_ACPI] =        { 0x1e090000, NVDIMM_ACPI_IO_LEN },
    [VIRT_PVTIME] =             { 0x1e0a0000, 0x00010000 },
    [VIRT_SECURE_GPIO] =        { 0x1e0b0000, 0x00001000 },
    [VIRT_ACPI_PCIHP] =         { 0x1e0c0000, ACPI_PCIHP_SIZE },
    [VIRT_MMIO] =               { 0x1e100000, 0x00000200 },
    /* ...repeating for a total of NUM_VIRTIO_TRANSPORTS, each of that size */
    [VIRT_GWDT_REFRESH] =       { 0x1e200000, 0x00001000 },
    [VIRT_GWDT_CONTROL] =       { 0x1e201000, 0x00001000 },

    [VIRT_PCIE_MMIO] =          { 0x20000000, 0x2eff0000 },
    [VIRT_PCIE_PIO] =           { 0x4eff0000, 0x00010000 },
    [VIRT_PCIE_ECAM] =          { 0x4f000000, 0x01000000 },

    [VIRT_MEM] =                { 0x80000000, 255 * GiB },
};

/*
 * With a GICv3 the interrupt controller moves: distributor and redistributors as in the
 * public gs101 device tree (0x10400000 and 0x10440000, room for 8 CPUs). The MSI frame and
 * the ITS have no counterpart there; one of them carries the MSIs of the PCIe host
 * (machine option msi=gicv2m, the default here, or msi=its).
 */
static MemMapEntry msoc_memmap_gicv3[VIRT_LOWMEMMAP_LAST];

static void msoc_memmap_gicv3_init(void)
{
    memcpy(msoc_memmap_gicv3, msoc_memmap_gicv2, sizeof(msoc_memmap_gicv3));
    msoc_memmap_gicv3[VIRT_CPUPERIPHS] = (MemMapEntry){ 0x10400000, 0x00140000 };
    msoc_memmap_gicv3[VIRT_GIC_DIST] =   (MemMapEntry){ 0x10400000, 0x00010000 };
    msoc_memmap_gicv3[VIRT_GIC_REDIST] = (MemMapEntry){ 0x10440000, 0x00100000 };
    msoc_memmap_gicv3[VIRT_GIC_V2M] =    (MemMapEntry){ 0x10600000, 0x00001000 };
    msoc_memmap_gicv3[VIRT_GIC_ITS] =    (MemMapEntry){ 0x10620000, 0x00020000 };
    /* GICv2 only */
    msoc_memmap_gicv3[VIRT_GIC_CPU] =    (MemMapEntry){ 0, 0 };
    msoc_memmap_gicv3[VIRT_GIC_HYP] =    (MemMapEntry){ 0, 0 };
    msoc_memmap_gicv3[VIRT_GIC_VCPU] =   (MemMapEntry){ 0, 0 };
}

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

    return s->pmu_regs[offset / 4];
}

static void msoc_pmu_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    MsocMachineState *s = opaque;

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

static const MemoryRegionOps msoc_pmu_ops = {
    .read = msoc_pmu_read,
    .write = msoc_pmu_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void (*virt_machine_init)(MachineState *machine);

static void msoc_init(MachineState *machine)
{
    MsocMachineState *s = MSOC_MACHINE(machine);
    VirtMachineState *vms = VIRT_MACHINE(machine);
    MemoryRegion *sysmem = get_system_memory();

    /* GICv3 unless the command line asks for a GICv2 */
    switch (vms->gic_version) {
    case VIRT_GIC_VERSION_2:
        vms->base_memmap = msoc_memmap_gicv2;
        break;
    case VIRT_GIC_VERSION_NOSEL:
        vms->gic_version = VIRT_GIC_VERSION_3;
        /* fall through */
    case VIRT_GIC_VERSION_3:
        msoc_memmap_gicv3_init();
        vms->base_memmap = msoc_memmap_gicv3;
        break;
    default:
        error_report("msoc: gic-version must be 2 or 3");
        exit(EXIT_FAILURE);
    }

    virt_machine_init(machine);

    /* Unmodelled blocks of the peripheral window: logged, read as zero. */
    create_unimplemented_device("msoc.sfr", MSOC_SFR_BASE, MSOC_SFR_SIZE);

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
