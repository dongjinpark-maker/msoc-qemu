LOCAL_DIR := $(GET_LOCAL_DIR)

MODULE := $(LOCAL_DIR)

GLOBAL_INCLUDES += $(LOCAL_DIR)/include

MODULE_SRCS += \
    $(LOCAL_DIR)/fastboot_cmd.c \
    $(LOCAL_DIR)/fastboot_sparse.c \
    $(LOCAL_DIR)/fastboot_tcp.c

MODULE_DEPS += \
    lib/part \
    lib/minip

include make/module.mk
