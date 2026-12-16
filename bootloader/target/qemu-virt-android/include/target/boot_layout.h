/*
 * Physical memory layout used while loading Android.
 *
 * Same idea as the *_BASE constants of the Exynos850 LK (platform/exynos3830.h), moved to
 * the DRAM of the QEMU "virt" machine. LK itself is linked at DRAM_BASE + 1 MiB when QEMU
 * loads it directly and at DRAM_BASE + 0x20000000 when TF-A loads it as BL33, so the Linux
 * kernel cannot sit at the bottom of DRAM as it does on Exynos. Needs 1 GiB of DRAM.
 *
 * Exynos calls the kernel load address KERNEL_BASE; upstream LK already uses that name for
 * its own virtual base, so it is LINUX_KERNEL_BASE here.
 */
#pragma once

#include <lk/compiler.h>

/* start of DRAM: 0x40000000 on QEMU virt, 0x80000000 on msoc */
#define DRAM_BASE               ((unsigned long)MEMBASE)

#define LINUX_KERNEL_BASE       (DRAM_BASE + 0x08000000UL)  /* 2 MiB aligned, text_offset 0 */
#define LINUX_KERNEL_MAX_SIZE   0x08000000UL
#define RAMDISK_BASE            (DRAM_BASE + 0x10000000UL)
#define RAMDISK_MAX_SIZE        0x08000000UL
#define DT_BASE                 (DRAM_BASE + 0x18000000UL)
#define DT_MAX_SIZE             0x00200000UL
/*
 * pvmfw (AVF): the pvmfw partition image is read and verified at PVMFW_IMAGE_BASE; pvmfw.bin
 * and its configuration data then go to the region handed to pKVM ("reserved-memory" node
 * compatible with linux,pkvm-guest-firmware-memory). pvmfw is linked for a 2 MiB image
 * (crosvm's guest firmware area is 4 MiB: image, then 2 MiB of scratch).
 */
#define PVMFW_IMAGE_BASE        (DRAM_BASE + 0x18400000UL)
#define PVMFW_IMAGE_MAX_SIZE    0x00200000UL
#define PVMFW_BASE              (DRAM_BASE + 0x1A000000UL)
#define PVMFW_SIZE              0x00200000UL
#define INIT_BOOT_BASE          (DRAM_BASE + 0x1C000000UL)
#define INIT_BOOT_MAX_SIZE      0x04000000UL
/* DRAM_BASE + 0x20000000 .. 0x2fffffff is left for LK when it runs as BL33 (S3d) */
#define BOOT_BASE               (DRAM_BASE + 0x30000000UL)
#define BOOT_MAX_SIZE           0x08000000UL
#define VENDOR_BOOT_BASE        (DRAM_BASE + 0x38000000UL)
#define VENDOR_BOOT_MAX_SIZE    0x08000000UL

/* fastboot download buffer (Exynos: CFG_FASTBOOT_TRANSFER_BUFFER); reserved only in fastboot */
#define FASTBOOT_TRANSFER_BUFFER        (DRAM_BASE + 0x40000000UL)
#define FASTBOOT_TRANSFER_BUFFER_SIZE   0x10000000UL

/* Reserve the boot image ranges above in LK's physical allocator. Returns 0 on success. */
int boot_mem_init(void);

/* Reserve one more range. Returns 0 on success, also when it is already reserved by this call. */
int boot_mem_reserve(unsigned long base, unsigned long size);

/* LK runs with the MMU on: translate a physical address above to a pointer. */
void *boot_phys_to_virt(unsigned long pa);
