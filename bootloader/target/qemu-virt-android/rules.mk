LOCAL_DIR := $(GET_LOCAL_DIR)

MODULE := $(LOCAL_DIR)

GLOBAL_INCLUDES += $(LOCAL_DIR)/include

# The same board code serves both machines: QEMU virt (default) and msoc.
PLATFORM := $(if $(ANDROID_BOOT_PLATFORM),$(ANDROID_BOOT_PLATFORM),qemu-virt-arm)

MODULE_SRCS += \
    $(LOCAL_DIR)/boot_mem.c \
    $(LOCAL_DIR)/bootinfo.c \
    $(LOCAL_DIR)/ab_update.c \
    $(LOCAL_DIR)/board.c \
    $(LOCAL_DIR)/kernel_jump.c \
    $(LOCAL_DIR)/kernel_jump_asm.S

MODULE_DEPS += \
    lib/part \
    lib/minip \
    lib/version \
    lib/cksum \
    lib/fdt \
    dev/bus/pci

include make/module.mk
