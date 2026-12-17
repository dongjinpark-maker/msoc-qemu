# ql-tipc: AOSP's Trusty IPC client for bootloaders (external/trusty/bootloader/ql-tipc), over
# FF-A to Trusty as a secure partition. Only the transport and the clients this bootloader uses
# (hwbcc, secretkeeper, keymaster) are built. The source is not part of this repository
# (scripts/trusty_fetch.sh puts it in src/trusty and applies
# patches/trusty-external-trusty-bootloader: FF-A version 1.2, ConfigureBootPatchlevel).
LOCAL_DIR := $(GET_LOCAL_DIR)

MODULE := $(LOCAL_DIR)

QL_ROOT := $(abspath $(LOCAL_DIR)/../../../src/trusty/external/trusty/bootloader)
QL_SRC := $(QL_ROOT)/ql-tipc

ifeq ($(wildcard $(QL_SRC)/trusty_dev_common.c),)
$(error ql-tipc not found in $(QL_SRC): run scripts/trusty_fetch.sh)
endif
ifeq ($(shell grep -c 'FFA_CURRENT_VERSION_MINOR (2U)' $(QL_SRC)/include/trusty/arm_ffa.h),0)
$(error ql-tipc in $(QL_SRC) asks for FF-A 1.0: run scripts/trusty_fetch.sh to apply patches/trusty-external-trusty-bootloader)
endif

# users include <trusty/hwbcc.h>, <trusty/secretkeeper.h>, <trusty/libtipc.h>
GLOBAL_INCLUDES += $(QL_SRC)/include $(QL_ROOT)/interface/include $(LOCAL_DIR)/shim

MODULE_COMPILEFLAGS += -DNS_ARCH_ARM64=1 \
    -Wno-shadow -Wno-sign-compare -Wno-strict-prototypes -Wno-missing-prototypes \
    -Wno-missing-declarations -Wno-unused-parameter -Wno-unused-variable

MODULE_SRCS += \
    $(LOCAL_DIR)/sysdeps_lk.c \
    $(QL_SRC)/arch/arm/trusty_dev.c \
    $(QL_SRC)/hwbcc.c \
    $(QL_SRC)/ipc.c \
    $(QL_SRC)/ipc_dev.c \
    $(QL_SRC)/keymaster.c \
    $(QL_SRC)/keymaster_serializable.c \
    $(QL_SRC)/secretkeeper.c \
    $(QL_SRC)/trusty_dev_common.c \
    $(QL_SRC)/util.c

include make/module.mk
