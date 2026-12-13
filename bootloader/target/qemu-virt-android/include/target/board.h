/*
 * Board services the boot flow asks for.
 *
 * On the Exynos850 these are SFR reads, PMIC/GPIO access, RPMB and SMC calls to EL3_MON and
 * LDFW. Each one is a function here so the boot flow in app/exynos_main does not change
 * when a hardware model replaces the placeholder.
 */
#pragma once

#include <lk/compiler.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define KEY_NOT_DETECT  0
#define KEY_DETECT      1

__BEGIN_CDECLS

/* Exynos: volume-up GPIO forces fastboot. No keys on this machine. */
int exynos_key_check(void);

/* Exynos: PMIC reset cause (WTSR / SMPL). 0 = nothing abnormal. */
int chk_smpl_wtsr(void);

/* Exynos: lock state kept in RPMB. 0 = unlocked, 1 = locked. */
int get_lock_state(void);

/* fastboot flashing lock/unlock. Returns 0 when the new state is stored. */
int set_lock_state(int locked);

/* Strings for fastboot getvar and androidboot.bootloader / androidboot.serialno. */
const char *board_bootloader_version(void);
const char *board_product_name(void);
void board_serialno(char *buf, size_t len);

/*
 * Give the bootloader a network address for fastboot and write it to addr as text.
 * Returns 0 when the interface is up.
 */
int board_fastboot_net_up(char *addr, size_t len);

/* Text for androidboot.bootreason. */
void board_boot_reason(char *buf, size_t len);

/*
 * The device tree that describes the board. Exynos takes it from vendor_boot and applies
 * the dtbo partition; on "virt" QEMU generates it and passes it to the first stage.
 */
const void *board_base_dtb(void);

/*
 * Kernel command line words that belong to the board, not to the boot images (console).
 * Cuttlefish keeps them in the uboot_env partition of its second disk.
 */
void board_extra_cmdline(char *buf, size_t len);

/*
 * Bootconfig text that belongs to the board. Cuttlefish generates it per device and puts
 * it in the bootconfig partition of its second disk. Returns the length copied.
 */
size_t board_bootconfig(char *buf, size_t len);

/* Stop devices from touching memory or raising interrupts before the kernel takes over. */
void board_quiesce(void);

void board_reset(void) __NO_RETURN;

/*
 * Leave the bootloader: MMU and data cache off, interrupts masked, x0 = dtb.
 * Both arguments are physical addresses.
 */
void board_jump_to_kernel(paddr_t entry, paddr_t dtb) __NO_RETURN;

/*
 * Ask the secure world who is there and print it: the secure OS (Trusty) answers through the
 * EL3 monitor; without one the monitor rejects the call. Exynos: LDFW/TZSW load status.
 */
void board_secure_os_probe(void);

/*
 * Additions to the kernel's device tree that depend on the firmware this bootloader was
 * built with. When Trusty runs as a secure partition (MSOC_TRUSTY_FFA, set by
 * scripts/tfa_build.sh for MSOC_SECURE_OS=hafnium MSOC_SP=trusty) the nodes Trusty's Linux
 * driver binds to are added. The bootloader itself makes no FF-A call for this.
 * Returns 0 or a libfdt error.
 */
int board_fixup_fdt(void *fdt);

/*
 * True if the kernel will be entered at EL2: the bootloader was started at EL2 and kept the
 * way back (see kernel_jump_asm.S). Otherwise the kernel starts at EL1 like the bootloader.
 */
bool board_kernel_at_el2(void);

__END_CDECLS
