# Android bootloader for the QEMU arm64 "virt" machine.
# Upstream LK plus the Android boot flow ported from the Exynos850 LK (see architecture.md).
ARCH := arm64
ARM_CPU := cortex-a53

# The bootloader runs on the boot CPU only. Secondary CPUs must stay off so that the
# kernel can bring them up through PSCI CPU_ON.
WITH_SMP := 0

TARGET := qemu-virt-android

MODULES += \
    app/exynos_main \
    app/shell
