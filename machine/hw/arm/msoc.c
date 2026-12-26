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
 *    power management unit (msoc_pmu.c: reset cause, the registers that survive a reset,
 *    software reset). Everywhere else in the SoC's register ranges there is nothing: the
 *    bus answers with a decode error, logged with "-d unimp". This includes the blocks the
 *    SoC has and this machine does not model yet. The machine option empty-sfr=zero makes
 *    these addresses read as zero and ignore writes instead, for the bring-up of software
 *    that touches such blocks;
 *  - it has the SoC's always-on sub-systems (msoc_subsys.c): the power management cores
 *    (Cortex-M) with their own memory, mailboxes to the AP and run control in the PMU.
 *    Their cores run at the speed step called 512 MHz, an eighth of full speed (machine
 *    option subsys-speed-shift).
 *    "-smp" counts the CPUs of the AP only. The machine option subsys=off leaves the
 *    sub-systems out;
 *  - with the machine option ufs=on it has the SoC's UFS host controller (msoc_ufs.c), and
 *    logical units are added with "-device ufs-lu". boot-storage=ufs makes the boot ROM read
 *    the first boot stages from the boot LU instead of from flash1;
 *  - a bus error (an access to an address where nothing is, see above) reaches the AP as the SoC's
 *    cores report it: a store, or a load from memory that is not Write-Back Normal memory
 *    (so any load or store of a device register), completes and leaves an SError pending;
 *    only a load from Write-Back Normal memory and a translation table walk take a
 *    synchronous External abort (patches/qemu/0020). The machine option async-abort=off
 *    gives QEMU's usual behaviour, all of them synchronous.
 *
 * A second machine type, "msoc-subsys-test", has the always-on sub-systems without the AP,
 * for tests that play the AP through the qtest protocol (scripts/subsys_test.sh).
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
#include "hw/arm/msoc.h"
#include "hw/arm/msoc_ufs.h"
#include "hw/arm/machines-qom.h"
#include "hw/arm/fdt.h"
#include "system/device_tree.h"
#include "hw/acpi/generic_event_device.h"
#include "hw/acpi/memory_hotplug.h"
#include "hw/acpi/pcihp.h"
#include "hw/mem/nvdimm.h"
#include "hw/misc/unimp.h"
#include "system/address-spaces.h"
#include "target/arm/cpu.h"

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

/* chip ID registers */
#define CHIPID_PRO_ID               0x0000
#define CHIPID_PRO_ID_VALUE         0xE9965000  /* Exynos 2600 (S5E9965) */

struct MsocMachineState {
    VirtMachineState parent;

    MemoryRegion chipid;
    MemoryRegion empty_sfr[2];
    MsocPmuState pmu;
    MsocAlive alive;
    MsocUfsState ufs_dev;
    MemoryRegion no_ufs_kw;
    bool subsys;
    bool ufs;
    bool async_abort;
    bool empty_sfr_zero;
    char *boot_storage;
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
#define MSOC_NUM_SPIS   928     /* the SoC's interrupt numbers go up to there */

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

/*
 * The part of the register ranges where no block is: what the default slave of the bus does.
 * The master gets a decode error. (An address no memory region covers gives the same answer;
 * a region of its own names the access in the log.)
 */
static MemTxResult msoc_empty_sfr_read(void *opaque, hwaddr offset, uint64_t *data,
                                       unsigned size, MemTxAttrs attrs)
{
    MemoryRegion *mr = opaque;

    *data = 0;
    qemu_log_mask(LOG_UNIMP, "msoc: %s read of empty SFR 0x%08" HWADDR_PRIx
                  ", size %u: decode error\n",
                  attrs.secure ? "secure" : "non-secure", mr->addr + offset, size);
    return MEMTX_DECODE_ERROR;
}

static MemTxResult msoc_empty_sfr_write(void *opaque, hwaddr offset, uint64_t value,
                                        unsigned size, MemTxAttrs attrs)
{
    MemoryRegion *mr = opaque;

    qemu_log_mask(LOG_UNIMP, "msoc: %s write of 0x%" PRIx64 " to empty SFR 0x%08" HWADDR_PRIx
                  ", size %u: decode error\n",
                  attrs.secure ? "secure" : "non-secure", value, mr->addr + offset, size);
    return MEMTX_DECODE_ERROR;
}

static const MemoryRegionOps msoc_empty_sfr_ops = {
    .read_with_attrs = msoc_empty_sfr_read,
    .write_with_attrs = msoc_empty_sfr_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    /* one answer for the whole access, whatever its size and alignment */
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .valid.unaligned = true,
    .impl.min_access_size = 1,
    .impl.max_access_size = 8,
    .impl.unaligned = true,
};

static void msoc_empty_sfr(Object *owner, MemoryRegion *sysmem, MemoryRegion *mr, bool zero)
{
    static const struct {
        const char *name;
        hwaddr base, size;
    } range[2] = {
        { "msoc.sfr0", MSOC_SFR0_BASE, MSOC_SFR0_SIZE },
        { "msoc.sfr1", MSOC_SFR1_BASE, MSOC_SFR1_SIZE },
    };

    for (int i = 0; i < ARRAY_SIZE(range); i++) {
        if (zero) {
            create_unimplemented_device(range[i].name, range[i].base, range[i].size);
            continue;
        }
        memory_region_init_io(&mr[i], owner, &msoc_empty_sfr_ops, &mr[i], range[i].name,
                              range[i].size);
        /* below everything else, also below create_unimplemented_device() */
        memory_region_add_subregion_overlap(sysmem, range[i].base, &mr[i], -1001);
    }
}

/* Chip ID and PMU_ALIVE: what both machine types have of the SoC's own blocks. */
static void msoc_soc_blocks(Object *owner, MemoryRegion *sysmem, MemoryRegion *chipid,
                            MsocPmuState *pmu)
{
    memory_region_init_io(chipid, owner, &msoc_chipid_ops, NULL, "msoc.chipid",
                          MSOC_CHIPID_SIZE);
    memory_region_add_subregion(sysmem, MSOC_CHIPID_BASE, chipid);

    object_initialize_child(owner, "pmu", pmu, TYPE_MSOC_PMU);
    sysbus_realize(SYS_BUS_DEVICE(pmu), &error_fatal);
    memory_region_add_subregion(sysmem, MSOC_PMU_BASE,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(pmu), 0));
}

static void (*virt_machine_init)(MachineState *machine);
static const CPUArchIdList *(*virt_possible_cpu_arch_ids)(MachineState *machine);
static CpuInstanceProperties (*virt_cpu_index_to_props)(MachineState *machine, unsigned index);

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

/* The monitor asks for every CPU, also for the cores of the sub-systems: they have no place there */
static CpuInstanceProperties msoc_cpu_index_to_props(MachineState *machine, unsigned index)
{
    return index < machine->possible_cpus->len ? virt_cpu_index_to_props(machine, index)
                                               : (CpuInstanceProperties) { };
}

/*
 * Device tree nodes of the two ESCA layers for the AP's kernel, after s5e9965-esca.dtsi of
 * the Galaxy S26 kernel source: the SRAM of each sub-system, where the firmware keeps
 * struct esca_framework in it (initdata-base), the mailbox interrupt, and for the PHY layer
 * the RTC tick the firmware's times are counted in. The address of the mailbox is not here:
 * the driver takes it from the firmware's tables.
 *
 * Different from that file: "dump" names the SRAM itself as what the driver copies when it
 * dumps the firmware's state (the vendor's entries name DRAM the bootloader fills).
 */
#define ESCA_IPC_PHY_FRAMEWORK  19
#define ESCA_IPC_APP_FRAMEWORK  ((1U << 31) + 16)
#define ESCA_LAYER_PHY0         0
#define ESCA_LAYER_APP          2

static void msoc_fdt_add_esca_layer(void *fdt, const char *name, uint32_t layer,
                                    uint32_t num_cores, hwaddr sram, hwaddr sram_size,
                                    uint32_t initdata, uint32_t channel, int spi,
                                    hwaddr dump_base, hwaddr dump_size)
{
    g_autofree char *node = g_strdup_printf("/%s@%" HWADDR_PRIx, name, sram);
    g_autofree char *dump = g_strdup_printf("%s/dump", node);
    g_autofree char *item = g_strdup_printf("%s/%s_sram", dump, name);

    qemu_fdt_add_subnode(fdt, node);
    qemu_fdt_setprop_string(fdt, node, "compatible", "samsung,exynos-esca");
    qemu_fdt_setprop_cell(fdt, node, "esca-layer", layer);
    qemu_fdt_setprop_cell(fdt, node, "num-cores", num_cores);
    qemu_fdt_setprop_cell(fdt, node, "initdata-base", initdata);
    qemu_fdt_setprop_cell(fdt, node, "esca-ipc-channel", channel);
    qemu_fdt_setprop_cells(fdt, node, "interrupts", GIC_FDT_IRQ_TYPE_SPI, spi,
                           GIC_FDT_IRQ_FLAGS_LEVEL_HI);
    if (layer == ESCA_LAYER_PHY0) {
        g_autofree char *timer = g_strdup_printf("%s/timer", node);
        g_autofree char *log = g_strdup_printf("%s/log", node);
        static const char names[] = "sram\0timer_apm";

        qemu_fdt_setprop_sized_cells(fdt, node, "reg", 2, sram, 2, sram_size,
                                     2, MSOC_RTC0_BASE + MSOC_RTC0_CURTICCNT, 2, 0x1000);
        qemu_fdt_setprop(fdt, node, "reg-names", names, sizeof(names));
        qemu_fdt_setprop_cell(fdt, node, "fvmap_offset", 0x48A00);
        qemu_fdt_add_subnode(fdt, timer);
        qemu_fdt_setprop_cell(fdt, timer, "timer_tick_max", 0xffffffff);
        qemu_fdt_setprop_cell(fdt, timer, "timer_period", MSOC_RTC0_TICK_NS);
        qemu_fdt_add_subnode(fdt, log);
        qemu_fdt_setprop_cell(fdt, log, "debug-log-level", 0);
        qemu_fdt_setprop_cell(fdt, log, "logging-period", 500);
    } else {
        qemu_fdt_setprop_sized_cells(fdt, node, "reg", 2, sram, 2, sram_size);
        qemu_fdt_setprop_string(fdt, node, "reg-names", "sram");
    }
    qemu_fdt_add_subnode(fdt, dump);
    qemu_fdt_add_subnode(fdt, item);
    qemu_fdt_setprop_cell(fdt, item, "sram-base", dump_base);
    qemu_fdt_setprop_cell(fdt, item, "size", dump_size);
}

static void msoc_fdt_add_esca(MachineState *machine)
{
    /* the part of APM0's SRAM the firmware shares with the AP starts 0x7000 into it */
    msoc_fdt_add_esca_layer(machine->fdt, "esca_phy0_layer", ESCA_LAYER_PHY0, 2,
                            MSOC_APM0_SRAM_BASE, MSOC_APM0_SRAM_SIZE, 0xE300,
                            ESCA_IPC_PHY_FRAMEWORK, MSOC_SPI_MAILBOX_APM12AP,
                            MSOC_APM0_SRAM_BASE + 0x7000, 0x50000);
    msoc_fdt_add_esca_layer(machine->fdt, "esca_app_layer", ESCA_LAYER_APP, 1,
                            MSOC_ASM_SRAM_BASE, MSOC_ASM_SRAM_SIZE, 0x7D00,
                            ESCA_IPC_APP_FRAMEWORK, MSOC_SPI_MAILBOX_ASM2AP,
                            MSOC_ASM_SRAM_BASE, MSOC_ASM_SRAM_SIZE);
}

/*
 * UFS host controller, after s5e9965-ufs.dtsi of the Galaxy S26 kernel source. Left out of the
 * node: what names pins (always-on), the ITS (support-esi), auto-hibernate and the memory
 * bus governor (devfreq, ufs-pm-qos). The two clocks are fixed ones.
 */
static uint32_t msoc_fdt_add_fixed_clock(void *fdt, const char *name, uint32_t hz)
{
    g_autofree char *node = g_strdup_printf("/%s", name);
    uint32_t phandle = qemu_fdt_alloc_phandle(fdt);

    qemu_fdt_add_subnode(fdt, node);
    qemu_fdt_setprop_string(fdt, node, "compatible", "fixed-clock");
    qemu_fdt_setprop_cell(fdt, node, "#clock-cells", 0);
    qemu_fdt_setprop_cell(fdt, node, "clock-frequency", hz);
    qemu_fdt_setprop_string(fdt, node, "clock-output-names", name);
    qemu_fdt_setprop_cell(fdt, node, "phandle", phandle);
    return phandle;
}

#define MSOC_UFS_ACLK_HZ    200000000
#define MSOC_UFS_UNIPRO_HZ  332000000

static void msoc_fdt_add_ufs(void *fdt)
{
    static const char node[] = "/ufs@38100000";
    static const char sysreg[] = "/sysreg_ufs@38020000";
    static const char sysreg_compat[] = "samsung,s5e9965-sysreg-ufs\0syscon";
    static const char reg_names[] =
        "ufs_mem\0unipro\0fmp\0phy\0cport\0pcs\0mcq\0mcq_sqd";
    static const char clock_names[] = "GATE_UFS_EMBD\0UFS_EMBD";
    uint32_t irqs[(1 + MSOC_UFS_NUM_MCQ_IRQ) * 3];
    uint8_t board = 2, lane = 2, gear = 5;
    uint32_t aclk = msoc_fdt_add_fixed_clock(fdt, "ufs-aclk", MSOC_UFS_ACLK_HZ);
    uint32_t unipro = msoc_fdt_add_fixed_clock(fdt, "ufs-unipro", MSOC_UFS_UNIPRO_HZ);
    uint32_t sysreg_phandle = qemu_fdt_alloc_phandle(fdt);

    qemu_fdt_add_subnode(fdt, sysreg);
    qemu_fdt_setprop(fdt, sysreg, "compatible", sysreg_compat, sizeof(sysreg_compat));
    qemu_fdt_setprop_sized_cells(fdt, sysreg, "reg", 2, MSOC_UFS_SYSREG_BASE, 2, 0x1000);
    qemu_fdt_setprop_cell(fdt, sysreg, "phandle", sysreg_phandle);

    for (int i = 0; i <= MSOC_UFS_NUM_MCQ_IRQ; i++) {
        /* the controller's own interrupt, then those of the queues, which follow it */
        irqs[i * 3] = cpu_to_be32(GIC_FDT_IRQ_TYPE_SPI);
        irqs[i * 3 + 1] = cpu_to_be32(MSOC_SPI_UFS_EMBD + i);
        irqs[i * 3 + 2] = cpu_to_be32(GIC_FDT_IRQ_FLAGS_LEVEL_HI);
    }
    qemu_fdt_add_subnode(fdt, node);
    qemu_fdt_setprop_string(fdt, node, "compatible", "samsung,exynos-ufs");
    /* the driver takes the first six by their position, the last two by name */
    qemu_fdt_setprop_sized_cells(fdt, node, "reg",
                                 2, MSOC_UFS_HCI_BASE, 2, 0x3000,
                                 2, MSOC_UFS_UNIPRO_BASE, 2, 0x8000,
                                 2, MSOC_UFS_FMP_BASE, 2, 0xA018,
                                 2, MSOC_UFS_PHY_BASE, 2, 0x4000,
                                 2, MSOC_UFS_CPORT_BASE, 2, 0x9000,
                                 2, MSOC_UFS_PCS_BASE, 2, 0x9400,
                                 2, MSOC_UFS_HCI_BASE + 0x400, 2, 0x600,
                                 2, MSOC_UFS_SQD_BASE, 2, 0x15100);
    qemu_fdt_setprop(fdt, node, "reg-names", reg_names, sizeof(reg_names));
    qemu_fdt_setprop(fdt, node, "interrupts", irqs, sizeof(irqs));
    qemu_fdt_setprop_cells(fdt, node, "clocks", aclk, unipro);
    qemu_fdt_setprop(fdt, node, "clock-names", clock_names, sizeof(clock_names));
    qemu_fdt_setprop_cells(fdt, node, "freq-table-hz", 0, 0, 0, 0);
    qemu_fdt_setprop(fdt, node, "brd-for-cal", &board, sizeof(board));
    qemu_fdt_setprop(fdt, node, "ufs,pmd-attr-lane", &lane, sizeof(lane));
    qemu_fdt_setprop(fdt, node, "ufs,pmd-attr-gear", &gear, sizeof(gear));
    qemu_fdt_setprop_cell(fdt, node, "gear-max-frequency", MSOC_UFS_UNIPRO_HZ);
    qemu_fdt_setprop(fdt, node, "dma-coherent", NULL, 0);
    qemu_fdt_setprop_cell(fdt, node, "samsung,sysreg-phandle", sysreg_phandle);
    qemu_fdt_setprop_cells(fdt, node, "ufs,phy_iso", 0x618, 0x1, 0x1);
    qemu_fdt_setprop_cells(fdt, node, "ufs,iocc", 0x700, 0x300000, 0x300000);
    /* one doorbell and one interrupt, not the queues of UFSHCI 4.0 */
    qemu_fdt_setprop(fdt, node, "samsung,mcq-not-supported", NULL, 0);
}

/* The page of the FMP wrapping key on a machine without the UFS block: reads 0, keeps nothing. */
static uint64_t msoc_no_ufs_kw_read(void *opaque, hwaddr offset, unsigned size)
{
    return 0;
}

static void msoc_no_ufs_kw_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
}

static const MemoryRegionOps msoc_no_ufs_kw_ops = {
    .read = msoc_no_ufs_kw_read,
    .write = msoc_no_ufs_kw_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void msoc_create_ufs(MsocMachineState *s, MemoryRegion *sysmem)
{
    VirtMachineState *vms = VIRT_MACHINE(s);
    SysBusDevice *sbd;

    object_initialize_child(OBJECT(s), "blk-ufs", &s->ufs_dev, TYPE_MSOC_UFS);
    sbd = SYS_BUS_DEVICE(&s->ufs_dev);
    /* booting from flash, no secure software uses the controller or would hand it over */
    if (vms->secure_sysmem && !g_strcmp0(s->boot_storage, "ufs")) {
        object_property_set_link(OBJECT(sbd), "secure-memory",
                                 OBJECT(vms->secure_sysmem), &error_fatal);
    }
    qdev_prop_set_bit(DEVICE(sbd), "no-secure-world", !vms->secure);
    sysbus_realize(sbd, &error_fatal);
    memory_region_add_subregion(sysmem, MSOC_BLK_UFS_BASE, sysbus_mmio_get_region(sbd, 0));
    sysbus_connect_irq(sbd, 0, qdev_get_gpio_in(vms->gic, MSOC_SPI_UFS_EMBD));
    msoc_fdt_add_ufs(MACHINE(s)->fdt);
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

    /* The cores of the AP: no other CPU exists yet. The property is there with TCG only. */
    for (int n = 0; n < machine->smp.cpus; n++) {
        Object *cpu = OBJECT(qemu_get_cpu(n));

        if (cpu && object_property_find(cpu, "async-ext-abort")) {
            object_property_set_bool(cpu, "async-ext-abort", s->async_abort, &error_abort);
        }
    }

    msoc_empty_sfr(OBJECT(machine), sysmem, s->empty_sfr, s->empty_sfr_zero);
    msoc_soc_blocks(OBJECT(machine), sysmem, &s->chipid, &s->pmu);

    if (s->subsys) {
        /* NULL if the machine was started with secure=off: one view for both worlds */
        MemoryRegion *secure_mem = vms->secure_sysmem;

        msoc_alive_create(&s->alive, OBJECT(machine), sysmem, secure_mem, &s->pmu,
                          qdev_get_gpio_in(vms->gic, MSOC_SPI_MAILBOX_APM12AP),
                          qdev_get_gpio_in(vms->gic, MSOC_SPI_MAILBOX_ASM2AP));
        msoc_fdt_add_esca(machine);
    }

    if (!s->ufs) {
        /* EL3_Monitor looks for the block when the normal world asks it to set up FMP */
        create_unimplemented_device("msoc-ufs", MSOC_BLK_UFS_BASE, MSOC_BLK_UFS_SIZE);
        /*
         * The FMP trusted app writes its wrapping key before it can see that nothing keeps it.
         * The device above would log the values.
         */
        memory_region_init_io(&s->no_ufs_kw, OBJECT(machine), &msoc_no_ufs_kw_ops, NULL,
                              "msoc-ufs.no-kw", 0x1000);
        memory_region_add_subregion(sysmem, MSOC_UFS_KW_BASE, &s->no_ufs_kw);
    } else {
        msoc_create_ufs(s, sysmem);
    }
    if (!g_strcmp0(s->boot_storage, "ufs")) {
        if (!s->ufs) {
            error_report("msoc: boot-storage=ufs needs ufs=on");
            exit(EXIT_FAILURE);
        }
        s->pmu.regs[MSOC_PMU_OM_STAT / 4] = MSOC_OM_STAT_UFS;
    }
}

static bool msoc_get_ufs(Object *obj, Error **errp)
{
    return MSOC_MACHINE(obj)->ufs;
}

static void msoc_set_ufs(Object *obj, bool value, Error **errp)
{
    MSOC_MACHINE(obj)->ufs = value;
}

static char *msoc_get_boot_storage(Object *obj, Error **errp)
{
    return g_strdup(MSOC_MACHINE(obj)->boot_storage);
}

static void msoc_set_boot_storage(Object *obj, const char *value, Error **errp)
{
    MsocMachineState *s = MSOC_MACHINE(obj);

    if (strcmp(value, "flash") && strcmp(value, "ufs")) {
        error_setg(errp, "boot-storage must be flash or ufs");
        return;
    }
    g_free(s->boot_storage);
    s->boot_storage = g_strdup(value);
}

static bool msoc_get_async_abort(Object *obj, Error **errp)
{
    return MSOC_MACHINE(obj)->async_abort;
}

static void msoc_set_async_abort(Object *obj, bool value, Error **errp)
{
    MSOC_MACHINE(obj)->async_abort = value;
}

static char *msoc_get_empty_sfr(Object *obj, Error **errp)
{
    return g_strdup(MSOC_MACHINE(obj)->empty_sfr_zero ? "zero" : "error");
}

static void msoc_set_empty_sfr(Object *obj, const char *value, Error **errp)
{
    if (strcmp(value, "error") && strcmp(value, "zero")) {
        error_setg(errp, "empty-sfr must be error or zero");
        return;
    }
    MSOC_MACHINE(obj)->empty_sfr_zero = !strcmp(value, "zero");
}

static bool msoc_get_subsys(Object *obj, Error **errp)
{
    return MSOC_MACHINE(obj)->subsys;
}

static void msoc_set_subsys(Object *obj, bool value, Error **errp)
{
    MSOC_MACHINE(obj)->subsys = value;
}

/* machine option of both machine types: the speed step of the sub-system cores */
static void msoc_add_speed_property(Object *obj, MsocAlive *alive)
{
    alive->speed_shift = MSOC_ALIVE_SPEED_SHIFT;
    object_property_add_uint8_ptr(obj, "subsys-speed-shift", &alive->speed_shift,
                                  OBJ_PROP_FLAG_READWRITE);
    object_property_set_description(obj, "subsys-speed-shift",
        "Speed step of the sub-system cores: they run at 1/2^n of full speed, n = 0..7 "
        "(default: 3, the step called 512 MHz)");
}

static void msoc_instance_init(Object *obj)
{
    MsocMachineState *s = MSOC_MACHINE(obj);
    VirtMachineState *vms = VIRT_MACHINE(obj);

    /* A SoC leaves reset in EL3, in its boot ROM, and has EL2. */
    vms->secure = true;
    vms->virt = true;

    vms->irqmap = msoc_irqmap;
    vms->num_spis = MSOC_NUM_SPIS;

    /*
     * MSIs of the PCIe host as SPIs through a GICv2m frame, also with a GICv3. With the ITS
     * a boot loader that uses MSIs has to enable LPIs, which cannot be switched off again
     * before the kernel takes over the GIC.
     */
    vms->msi_controller = VIRT_MSI_CTRL_GICV2M;

    s->subsys = true;
    s->async_abort = true;
    s->boot_storage = g_strdup("flash");
    msoc_add_speed_property(obj, &s->alive);
}

static void msoc_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = "Mobile SoC reference machine (virt devices, SoC-style memory map and boot)";
    virt_machine_init = mc->init;
    mc->init = msoc_init;
    virt_possible_cpu_arch_ids = mc->possible_cpu_arch_ids;
    mc->possible_cpu_arch_ids = msoc_possible_cpu_arch_ids;
    virt_cpu_index_to_props = mc->cpu_index_to_instance_props;
    mc->cpu_index_to_instance_props = msoc_cpu_index_to_props;
    /* the cores of the sub-systems, which -smp does not count (patches/qemu/0011) */
    mc->num_aux_cpus = MSOC_ALIVE_NUM_CPUS;

    object_class_property_add_bool(oc, "subsys", msoc_get_subsys, msoc_set_subsys);
    object_class_property_set_description(oc, "subsys",
        "Set on/off to have the always-on sub-systems (power management cores) or not "
        "(default: on)");
    object_class_property_add_bool(oc, "async-abort", msoc_get_async_abort,
                                   msoc_set_async_abort);
    object_class_property_set_description(oc, "async-abort",
        "Set on/off to report a bus error of a store or of a device register load to the "
        "AP as an SError, as the SoC's cores do, or as a synchronous abort (default: on)");
    object_class_property_add_str(oc, "empty-sfr", msoc_get_empty_sfr, msoc_set_empty_sfr);
    object_class_property_set_description(oc, "empty-sfr",
        "Answer of the SoC's register ranges where no block is modelled: error (a decode "
        "error on the bus) or zero (read as zero, writes ignored) (default: error)");
    object_class_property_add_bool(oc, "ufs", msoc_get_ufs, msoc_set_ufs);
    object_class_property_set_description(oc, "ufs",
        "Set on/off to have the UFS host controller or not (default: off)");
    object_class_property_add_str(oc, "boot-storage", msoc_get_boot_storage,
                                  msoc_set_boot_storage);
    object_class_property_set_description(oc, "boot-storage",
        "Storage the boot ROM reads from: flash or ufs (default: flash)");
}

/*
 * "msoc-subsys-test": the always-on sub-systems, their mailboxes, the PMU and the chip ID,
 * without the AP. CPU 0 is a stand-in for the AP that never runs: the qtest protocol reads
 * and writes through the address space of the first CPU, which is the AP's view this way.
 */
#define TYPE_MSOC_SUBSYS_TEST_MACHINE   MACHINE_TYPE_NAME("msoc-subsys-test")
OBJECT_DECLARE_SIMPLE_TYPE(MsocSubsysTestState, MSOC_SUBSYS_TEST_MACHINE)

struct MsocSubsysTestState {
    MachineState parent;

    MemoryRegion chipid;
    MemoryRegion empty_sfr[2];
    MsocPmuState pmu;
    MsocAlive alive;
};

static void msoc_subsys_test_init(MachineState *machine)
{
    MsocSubsysTestState *s = MSOC_SUBSYS_TEST_MACHINE(machine);
    MemoryRegion *sysmem = get_system_memory();
    Object *ap = object_new(machine->cpu_type);

    object_property_add_child(OBJECT(machine), "ap", ap);
    object_property_set_bool(ap, "start-powered-off", true, &error_abort);
    qdev_realize_and_unref(DEVICE(ap), NULL, &error_fatal);

    msoc_empty_sfr(OBJECT(machine), sysmem, s->empty_sfr, false);
    msoc_soc_blocks(OBJECT(machine), sysmem, &s->chipid, &s->pmu);
    msoc_alive_create(&s->alive, OBJECT(machine), sysmem, NULL, &s->pmu, NULL, NULL);
}

static void msoc_subsys_test_instance_init(Object *obj)
{
    msoc_add_speed_property(obj, &MSOC_SUBSYS_TEST_MACHINE(obj)->alive);
}

static void msoc_subsys_test_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = "Always-on sub-systems of msoc without the AP (for qtest)";
    mc->init = msoc_subsys_test_init;
    mc->default_cpu_type = ARM_CPU_TYPE_NAME("cortex-a55");
    mc->default_cpus = mc->min_cpus = mc->max_cpus = 1;
    mc->num_aux_cpus = MSOC_ALIVE_NUM_CPUS;
    /* 4K pages as in msoc, so that the cores run under the same conditions here */
    mc->minimum_page_bits = 12;
    mc->no_floppy = mc->no_cdrom = mc->no_parallel = 1;
}

static const TypeInfo msoc_machine_info = {
    .name          = TYPE_MSOC_MACHINE,
    .parent        = TYPE_VIRT_MACHINE,
    .instance_size = sizeof(MsocMachineState),
    .instance_init = msoc_instance_init,
    .class_init    = msoc_class_init,
    .interfaces    = aarch64_machine_interfaces,
};

static const TypeInfo msoc_subsys_test_machine_info = {
    .name          = TYPE_MSOC_SUBSYS_TEST_MACHINE,
    .parent        = TYPE_MACHINE,
    .instance_size = sizeof(MsocSubsysTestState),
    .instance_init = msoc_subsys_test_instance_init,
    .class_init    = msoc_subsys_test_class_init,
    .interfaces    = aarch64_machine_interfaces,
};

static void msoc_machine_register(void)
{
    type_register_static(&msoc_machine_info);
    type_register_static(&msoc_subsys_test_machine_info);
}

type_init(msoc_machine_register);
