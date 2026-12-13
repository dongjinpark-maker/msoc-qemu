# libavb from AOSP external/avb, built for LK.
# The source is not part of this repository: scripts/src_fetch.sh puts it in src/avb.
LOCAL_DIR := $(GET_LOCAL_DIR)

MODULE := $(LOCAL_DIR)

AVB_SRC := $(abspath $(LOCAL_DIR)/../../../src/avb)

ifeq ($(wildcard $(AVB_SRC)/libavb/libavb.h),)
$(error libavb source not found in $(AVB_SRC): run scripts/src_fetch.sh avb)
endif

# users include <libavb/libavb.h>
GLOBAL_INCLUDES += $(AVB_SRC)

MODULE_INCLUDES += $(AVB_SRC)/libavb/crypto

MODULE_COMPILEFLAGS += -DAVB_COMPILATION -Wno-missing-prototypes -Wno-missing-declarations -Wno-shadow -Wno-sign-compare

MODULE_SRCS += \
    $(AVB_SRC)/libavb/avb_chain_partition_descriptor.c \
    $(AVB_SRC)/libavb/avb_cmdline.c \
    $(AVB_SRC)/libavb/avb_crc32.c \
    $(AVB_SRC)/libavb/avb_crypto.c \
    $(AVB_SRC)/libavb/avb_descriptor.c \
    $(AVB_SRC)/libavb/avb_footer.c \
    $(AVB_SRC)/libavb/avb_hash_descriptor.c \
    $(AVB_SRC)/libavb/avb_hashtree_descriptor.c \
    $(AVB_SRC)/libavb/avb_kernel_cmdline_descriptor.c \
    $(AVB_SRC)/libavb/avb_mldsa.c \
    $(AVB_SRC)/libavb/avb_property_descriptor.c \
    $(AVB_SRC)/libavb/avb_rsa.c \
    $(AVB_SRC)/libavb/avb_slot_verify.c \
    $(AVB_SRC)/libavb/avb_util.c \
    $(AVB_SRC)/libavb/avb_vbmeta_image.c \
    $(AVB_SRC)/libavb/avb_version.c \
    $(AVB_SRC)/libavb/crypto/mldsa_impl.c \
    $(AVB_SRC)/libavb/crypto/sha256_impl.c \
    $(AVB_SRC)/libavb/crypto/sha512_impl.c \
    $(LOCAL_DIR)/avb_sysdeps_lk.c

include make/module.mk
