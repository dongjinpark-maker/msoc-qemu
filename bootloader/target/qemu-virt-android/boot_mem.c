/*
 * Reserves the fixed load addresses of target/boot_layout.h.
 */
#include <target/boot_layout.h>

#include <kernel/vm.h>
#include <lk/err.h>
#include <lk/list.h>
#include <stdio.h>

static const struct {
    const char *name;
    unsigned long base;
    unsigned long size;
} boot_regions[] = {
    { "kernel",      LINUX_KERNEL_BASE, LINUX_KERNEL_MAX_SIZE },
    { "ramdisk",     RAMDISK_BASE,      RAMDISK_MAX_SIZE },
    { "dtb",         DT_BASE,           DT_MAX_SIZE },
    { "pvmfw image", PVMFW_IMAGE_BASE,  PVMFW_IMAGE_MAX_SIZE },
    { "pvmfw",       PVMFW_BASE,        PVMFW_SIZE },
    { "init_boot",   INIT_BOOT_BASE,    INIT_BOOT_MAX_SIZE },
    { "boot",        BOOT_BASE,         BOOT_MAX_SIZE },
    { "vendor_boot", VENDOR_BOOT_BASE,  VENDOR_BOOT_MAX_SIZE },
};

static struct list_node boot_pages = LIST_INITIAL_VALUE(boot_pages);
static int boot_mem_ready;

int boot_mem_init(void) {
    if (boot_mem_ready) {
        return 0;
    }

    for (size_t i = 0; i < countof(boot_regions); i++) {
        uint count = boot_regions[i].size / PAGE_SIZE;
        size_t got = pmm_alloc_range(boot_regions[i].base, count, &boot_pages);

        if (got != count) {
            printf("boot_mem: cannot reserve %s at 0x%lx (%zu of %u pages)\n",
                   boot_regions[i].name, boot_regions[i].base, got, count);
            return ERR_NO_MEMORY;
        }
    }

    boot_mem_ready = 1;
    return 0;
}

int boot_mem_reserve(unsigned long base, unsigned long size) {
    static unsigned long done_base, done_size;
    const uint count = size / PAGE_SIZE;

    if (base == done_base && size == done_size) {
        return 0;
    }
    if (pmm_alloc_range(base, count, &boot_pages) != count) {
        return ERR_NO_MEMORY;
    }
    done_base = base;
    done_size = size;
    return 0;
}

void *boot_phys_to_virt(unsigned long pa) {
    return paddr_to_kvaddr(pa);
}
