# Trusty as a secure partition under Hafnium (SPMC at S-EL2) on the msoc machine (S5).
#
# Builds two images: Trusty (lk.bin; it talks FF-A to the SPMC instead of SMCs to a Trusty
# dispatcher) and Hafnium (hafnium.bin) for the machine's addresses. The file is linked into
# src/trusty/trusty/device/arm/generic-arm64/project/ by scripts/trusty_fetch.sh; the
# manifests that go with it are in project/msoc-hafnium/ of this repository.
#
# Derived from Trusty's qemu-generic-arm64-gicv3-hafnium-test-debug.mk, without the QEMU,
# Linux and test parts of that project.

# Directory of this file in the project repository (the Trusty tree only has a link to it)
MSOC_TRUSTY_PROJECT_DIR := $(patsubst %/,%,$(dir $(realpath $(lastword $(MAKEFILE_LIST)))))

KERNEL_32BIT := false
DEBUG := 1
GIC_VERSION := 3

HAFNIUM := 1
SPMC_EL := 2
# Memory of the partition, given at build time (as the Android 17 project does): Hafnium of
# that release starts a partition with x0 = 0, so Trusty's default protocol (memory size in
# x0) maps only one 2 MiB block and faults on its first BSS store. Load address and size are
# those of trusty.dts and tos_fw_config.dts in project/msoc-hafnium; the image starts 16 KiB
# in (entrypoint-offset).
ARM64_BOOT_PROTOCOL := STATIC
MEMBASE := 0x04000000
MEMSIZE := 0x08000000
KERNEL_LOAD_OFFSET := 0x4000
# with an SPMC: FF-A message loop, console through FF-A
LIB_SM_WITH_FFA_LOOP := true
GENERIC_ARM64_DEBUG := FFA
# as Trusty's QEMU projects do with an SPMC: one interrupt signal, simpler FF-A handling
ARM_MERGE_FIQ_IRQ := true
# CPU numbering of the firmware: TF-A for msoc has PLATFORM_CORE_COUNT = 32 in clusters of 16,
# and the partition manifest gives Trusty that many execution contexts
SMP_MAX_CPUS := 32
SMP_CPU_CLUSTER_SHIFT := 4
# Trusty programs the EL1 physical timer. Hafnium traps those registers, runs the timer on
# its own S-EL2 physical timer and delivers the interrupt as a virtual interrupt
# (HF_VIRTUAL_TIMER_INTID).
TIMER_ARM_GENERIC_SELECTED := CNTP
GLOBAL_DEFINES += CACHE_LINE=64
# Early identity mapping with 4K pages (2 MiB blocks, physical addresses below 512 MiB), as in
# Trusty's QEMU projects. The default uses 64K pages and needs its table 64K-aligned, which it
# is not when the image sits 0x4000 into the partition package. msoc's secure RAM ends at
# 0x10000000, inside the 512 MiB.
GLOBAL_DEFINES += MMU_IDENT_SIZE_SHIFT=29

# Secure storage for the trusted apps (KeyMint, Gatekeeper), set up as Trusty's emulator
# projects have it (qemu-inc.mk). The storage app derives the key of the RPMB device with
# HKDF from the hardware key service instead of being handed one, and programs it into a
# device that has none yet. Provisioning (attestation keys) stays allowed.
WITH_HKDF_RPMB_KEY := true
STATIC_SYSTEM_STATE_FLAG_PROVISIONING_ALLOWED := 1
# Secretkeeper TA: secrets of protected VMs (Microdroid) with rollback protection. Its key is
# new at every boot; the bootloader asks for it on the TA's bootloader port and puts it in
# pvmfw's VM reference DT (bootloader/app/exynos_main/boot/tee_session.c, pvmfw.c). Its data is
# in tamper-detect storage (RPMB).
SECRETKEEPER_ENABLED := true

include project/generic-arm-tz-inc.mk
# Not on this platform, and the secure OS slot of the boot storage (12.5 MiB,
# tfa/plat/msoc/include/msoc_boot0.h) has no room for them next to Secretkeeper: the samples and
# mocks of Trusty's reference project (hello-world trusted HAL, ConfirmationUI with its mock
# secure display, Cast authentication). Nothing here uses them; Cuttlefish's ConfirmationUI is
# its own.
TRUSTY_BUILTIN_USER_TASKS := $(filter-out \
	trusty/user/app/sample/rust-hello-world-trusted-hal/app \
	trusty/user/app/confirmationui \
	trusty/user/app/sample/secure_fb_mock_impl \
	trusty/user/app/cast-auth/app, \
	$(TRUSTY_BUILTIN_USER_TASKS))

# The RPMB device is the well-known unit of the UFS device; Android's storageproxyd passes the
# frames on (architecture.md). With virtio disks it is a program on the host (host_tools/rpmb_dev).
# UFS wants the number of blocks in a read request, eMMC (the default) a 0 there; the program
# does not look at the field.
STORAGE_RPMB_PROTOCOL := UFS
MODULES += trusty/user/app/storage/rpmb_dev

# Boot-time check of the timer interrupt path under the SPMC. It reports on the console
# ("msoc selftest: ..."): two lines while Trusty boots, one more when the normal world first
# runs Trusty again. The module is in this repository next to this file.
MODULES += $(MSOC_TRUSTY_PROJECT_DIR)/msoc-selftest

# The TIPC test server (ports com.android.ipc-unittest.srv.*). A protected VM reaches it over
# virtio-vsock over virtio-msg over FF-A: the TIPC unit test of the Trusty test VM
# (scripts/trusty_vm_build.sh test) connects to it through its vsock forwarder, as AOSP's
# VirtioVsockOverVirtioMsgFFATargetTest does against the TEE.
TRUSTY_BUILTIN_USER_TASKS += trusty/user/base/lib/tipc/test/srv

# FMP trusted app: wrapping keys of the UFS inline encryption, for Android's hardware-wrapped
# keys. Its registers are a device region in msoc-hafnium/{trusty,tos_fw_config}.dts.
TRUSTY_BUILTIN_USER_TASKS += $(realpath $(MSOC_TRUSTY_PROJECT_DIR)/../app/fmp)

# Hafnium for msoc: GICv3 and console UART of the machine, loaded at the start of the
# secure OS memory (tfa/plat/msoc/include/platform_def.h: SEC_DRAM_BASE)
HAFNIUM_PLATFORM := secure_qemu_aarch64
HAFNIUM_HW_GICD_BASE := 0x10200000
HAFNIUM_HW_GICR_BASE := 0x10260000
HAFNIUM_HW_PL011_BASE := 0x10840000
HAFNIUM_HW_ORIGIN_ADDRESS := 0x02200000
include external/hafnium/rules.mk
