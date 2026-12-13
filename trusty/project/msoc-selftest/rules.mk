# msoc: boot-time check for Trusty as a secure partition (see selftest.c).
# A Trusty kernel module; trusty/project/msoc-trusty-hafnium.mk adds it to the build.

LOCAL_DIR := $(GET_LOCAL_DIR)

MODULE := $(LOCAL_DIR)

MODULE_SRCS += \
	$(LOCAL_DIR)/selftest.c \

include make/module.mk
