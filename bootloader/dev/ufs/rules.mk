# UFS host controller driver for the bootloader: see ufs.c
LOCAL_DIR := $(GET_LOCAL_DIR)

MODULE := $(LOCAL_DIR)

MODULE_SRCS += $(LOCAL_DIR)/ufs.c

MODULE_DEPS += \
    lib/bio

include make/module.mk
