LOCAL_DIR := $(GET_LOCAL_DIR)

MODULE := $(LOCAL_DIR)

MODULE_INCLUDES += $(LOCAL_DIR)/include

MODULE_SRCS += \
    $(LOCAL_DIR)/exynos_main.c \
    $(LOCAL_DIR)/boot/cmd_boot.c \
    $(LOCAL_DIR)/boot/cmd_scatter_load_boot.c \
    $(LOCAL_DIR)/boot/avb_main.c \
    $(LOCAL_DIR)/boot/avb_ops.c

MODULE_DEPS += \
    lib/part \
    lib/fastboot \
    lib/libavb \
    lib/fdt \
    lib/console

include make/module.mk
