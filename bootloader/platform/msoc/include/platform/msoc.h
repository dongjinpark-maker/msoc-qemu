/*
 * Memory map of the "msoc" QEMU machine as LK needs it (machine/hw/arm/msoc.c in the project
 * has the full map). Same macro names as upstream's platform/qemu-virt.h.
 *
 * Use of this source code is governed by a MIT-style license that can be found in the
 * LICENSE file of LK or at https://opensource.org/licenses/MIT
 */
#pragma once

/* DRAM */
#define MEMORY_BASE_PHYS     (0x80000000)
#define MEMORY_APERTURE_SIZE (30ULL * 1024 * 1024 * 1024)

/* everything below DRAM is mapped as device memory at the top of the kernel address space */
#define PERIPHERAL_BASE_PHYS (0)
#define PERIPHERAL_BASE_SIZE (0x80000000UL)             // 2GB
#define PERIPHERAL_BASE_VIRT (0xffffffff80000000ULL)    // -2GB

/* individual peripherals in this mapping */
#define UART_BASE           (PERIPHERAL_BASE_VIRT + 0x10840000)
#define UART_SIZE           (0x00001000)
#define CHIPID_BASE         (PERIPHERAL_BASE_VIRT + 0x10000000)
#define CHIPID_PRO_ID       (CHIPID_BASE + 0x0)
#define PMU_BASE            (PERIPHERAL_BASE_VIRT + 0x14860000)
#define PMU_SIZE            (0x00010000)
#define UFS_HCI_BASE        (PERIPHERAL_BASE_VIRT + 0x38100000)

/* PMU_ALIVE registers (offsets of the Exynos 2600) and RST_STAT bits (names as in the
 * Exynos850 bootloader) */
#define PMU_RST_STAT        (PMU_BASE + 0x0404)
#define PMU_INFORM3         (PMU_BASE + 0x080c)
#define PMU_SYSIP_DAT0      (PMU_BASE + 0x0190)
#define SWRESET             (1U << 29)
#define WARM_RESET          (1U << 28)
#define LITTLE_WDT_RESET    (1U << 24)
#define BIG_WDT_RESET       (1U << 23)
#define PIN_RESET           (1U << 16)
#define NUM_VIRTIO_TRANSPORTS 32
#define VIRTIO_BASE         (PERIPHERAL_BASE_VIRT + 0x42100000)
#define VIRTIO_SIZE         (NUM_VIRTIO_TRANSPORTS * 0x200)

/* interrupts (the machine keeps the virt machine's interrupt numbers) */
#define ARM_GENERIC_TIMER_VIRTUAL_INT 27
#define ARM_GENERIC_TIMER_PHYSICAL_INT 30
#define UART0_INT   (32 + 1)
#define PCIE_INT_BASE (32 + 3)
#define VIRTIO0_INT_BASE (32 + 16)
/* covers the SPIs behind QEMU's GICv2m frame (interrupts 208..271); a multiple of 32 for
 * the GIC register loops */
#define MAX_INT 288
