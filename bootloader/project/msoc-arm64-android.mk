# Android bootloader for the "msoc" QEMU machine (machine/hw/arm/msoc.c).
# Same bootloader as qemu-virt-arm64-android on a different LK platform.
ARCH := arm64
ARM_CPU := cortex-a53

# The bootloader runs on the boot CPU only (see qemu-virt-arm64-android.mk).
WITH_SMP := 0

ANDROID_BOOT_PLATFORM := msoc
TARGET := qemu-virt-android

MODULES += \
    app/exynos_main \
    app/shell
