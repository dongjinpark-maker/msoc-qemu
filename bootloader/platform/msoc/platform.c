/*
 * Copyright (c) 2012-2015 Travis Geiselbrecht
 *
 * Use of this source code is governed by a MIT-style
 * license that can be found in the LICENSE file or at
 * https://opensource.org/licenses/MIT
 */
/*
 * LK platform for the "msoc" QEMU machine: upstream platform/qemu-virt-arm with the memory
 * map of msoc (see include/platform/msoc.h). GIC, PCI and memory size still come from the
 * device tree the machine provides.
 */
#include <platform/msoc.h>

#include <arch.h>
#include <lk/err.h>
#include <lk/debug.h>
#include <lk/trace.h>
#include <lk/reg.h>
#include <stdio.h>
#include <dev/bus/pci.h>
#include <dev/interrupt/arm_gic.h>
#include <dev/power/psci.h>
#include <dev/timer/arm_generic.h>
#include <dev/ufs.h>
#include <dev/virtio.h>
#include <dev/virtio/net.h>
#include <lib/fdtwalk.h>
#include <libfdt.h>
#include <lk/init.h>
#include <kernel/vm.h>
#include <kernel/spinlock.h>
#include <platform.h>
#include <platform/gic.h>
#include <platform/interrupts.h>

#if WITH_LIB_MINIP
#include <lib/minip.h>
#endif
#if WITH_DEV_UART_PL011
#include <dev/uart/pl011.h>
#endif
#if WITH_RUST_DEV_PL011
#include <rust/dev-pl011.h>
#endif

#define LOCAL_TRACE 0

#define DEFAULT_MEMORY_SIZE (MEMSIZE) /* try to fetch from the emulator via the fdt */

/* initial memory mappings. parsed by start.S */
struct mmu_initial_mapping mmu_initial_mappings[] = {
    /* all of memory */
    {
        .phys = MEMORY_BASE_PHYS,
        .virt = KERNEL_BASE,
        .size = MEMORY_APERTURE_SIZE,
        .flags = 0,
        .name = "memory"
    },

    /* the address space below DRAM: boot ROM, SoC peripherals, PCIe windows */
    {
        .phys = PERIPHERAL_BASE_PHYS,
        .virt = PERIPHERAL_BASE_VIRT,
        .size = PERIPHERAL_BASE_SIZE,
        .flags = MMU_INITIAL_MAPPING_FLAG_DEVICE,
        .name = "peripherals"
    },

    /* null entry to terminate the list */
    { 0 }
};

const void *fdt = (void *)KERNEL_BASE;

const void *get_fdt(void) {
    return fdt;
}

void platform_early_init(void) {
    const struct pl011_config uart_config = {
        .base = UART_BASE,
        .irq = UART0_INT,
        .flag = PL011_FLAG_DEBUG_UART,
    };

    pl011_init_early(0, &uart_config);

    arm_generic_timer_init(ARM_GENERIC_TIMER_VIRTUAL_INT, 0);

    if (LOCAL_TRACE) {
        LTRACEF("dumping FDT at %p\n", fdt);
        fdt_walk_dump(fdt);
    }

    // detect physical memory layout from the device tree
    fdtwalk_setup_memory(fdt, MEMORY_BASE_PHYS, MEMORY_BASE_PHYS, DEFAULT_MEMORY_SIZE);

    // initialize cmdline from device tree
    fdtwalk_setup_cmdline(fdt);
}

void platform_postvm_init(uint level) {
    // Initialize the interrupt controller from the device tree.
    // Do it at this run level so the gic can map its registers.
    if (fdtwalk_setup_gic(fdt) != NO_ERROR) {
        panic("failed to initialize GIC from FDT\n");
    }
}

LK_INIT_HOOK(platform_postvm_init, platform_postvm_init, LK_INIT_LEVEL_VM);

/* Reset cause as the PMU recorded it. Same output as the Exynos850 bootloader. */
static void display_rst_stat(uint32_t rst_stat) {
    switch (rst_stat & (WARM_RESET | LITTLE_WDT_RESET | BIG_WDT_RESET | PIN_RESET | SWRESET)) {
        case WARM_RESET:
            printf("rst_stat:0x%x / WARMRESET\n", rst_stat);
            break;
        case LITTLE_WDT_RESET:
            printf("rst_stat:0x%x / CL0_WDTRESET\n", rst_stat);
            break;
        case BIG_WDT_RESET:
            printf("rst_stat:0x%x / CL2_WDTRESET\n", rst_stat);
            break;
        case PIN_RESET:
            printf("rst_stat:0x%x / PINRESET\n", rst_stat);
            break;
        case SWRESET:
            printf("rst_stat:0x%x / SWRESET\n", rst_stat);
            break;
        default:
            printf("rst_stat:0x%x\n", rst_stat);
            break;
    }
}

void platform_init(void) {
    pl011_init(0);

    printf("chip id: 0x%x\n", *REG32(CHIPID_PRO_ID));
    display_rst_stat(*REG32(PMU_RST_STAT));

    // start secondary cores
    fdtwalk_setup_cpus_arm(fdt);

    /* configure and start pci from device tree */
    status_t err = fdtwalk_setup_pci(fdt);
    if (err >= NO_ERROR) {
        // start the bus manager
        pci_bus_mgr_init();

        // assign resources to all devices in case they need it
        pci_bus_mgr_assign_resources();

        // scan for an initialize any virtio devices
        virtio_pci_init();
    }

    /* detect any virtio devices */
    uint virtio_irqs[NUM_VIRTIO_TRANSPORTS];
    for (int i = 0; i < NUM_VIRTIO_TRANSPORTS; i++) {
        virtio_irqs[i] = VIRTIO0_INT_BASE + i;
    }

    virtio_mmio_detect((void *)VIRTIO_BASE, NUM_VIRTIO_TRANSPORTS, virtio_irqs, 0x200);

    /* the machine has the UFS controller only when it is asked for one (msoc,ufs=on) */
    if (!fdt_check_header(fdt) &&
        fdt_node_offset_by_compatible(fdt, -1, "samsung,exynos-ufs") >= 0) {
        ufs_init(UFS_HCI_BASE);
    }
}

#if WITH_DEV_BUS_PCI
status_t platform_pci_int_line_to_vector(unsigned int pci_int_line, pci_location_t loc,
        unsigned int *vector) {
    (void)pci_int_line;
    (void)loc;
    (void)vector;

    // QEMU virt arm uses INTx pin swizzling for legacy routing.
    return ERR_NOT_SUPPORTED;
}

status_t platform_pci_int_pin_to_vector(unsigned int pci_int_pin, pci_location_t loc,
    unsigned int *vector) {

    // Fallback for a device tree without an interrupt-map (fdtwalk routes through the map when
    // there is one). QEMU arm virt machine uses standard PCI swizzle on 4 legacy IRQs:
    // irq = first_irq + ((pin - 1 + slot) % 4), where pin is 1..4.
    // first_irq here is PCIE_INT_BASE. Only right for devices on the root bus.
    if (pci_int_pin < 1 || pci_int_pin > 4) {
        return ERR_OUT_OF_RANGE;
    }

    *vector = PCIE_INT_BASE + ((pci_int_pin - 1 + loc.dev) % 4);
    return NO_ERROR;
}
#endif

// PCI MSI goes through the device tree's msi-map to the GIC (see fdtwalk_setup_pci), so the
// platform hands out none itself.
status_t platform_allocate_interrupts(size_t count, uint align_log2, bool msi, unsigned int *vector) {
    return ERR_NOT_SUPPORTED;
}

status_t platform_compute_msi_values(unsigned int vector, unsigned int cpu, bool edge,
                                     uint64_t *msi_address_out, uint16_t *msi_data_out) {
    return ERR_NOT_SUPPORTED;
}

void platform_halt(platform_halt_action suggested_action, platform_halt_reason reason) {
    // Use the default halt implementation using psci as the reset and shutdown implementation.
    platform_halt_default(suggested_action, reason, &psci_system_reset, &psci_system_off);
}
