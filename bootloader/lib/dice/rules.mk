# DICE for the bootloader: open-dice (the reference implementation, Android profile) with
# Ed25519, SHA-512 and HKDF-SHA-512. Used to hand a DICE chain to pvmfw (app/exynos_main/boot/pvmfw.c).
#
# Sources outside this repository (scripts/trusty_fetch.sh puts them in src/trusty):
#   open-dice   external/open-dice
#   Ed25519     the curve25519 C code of the ring crate, external/rust/android-crates-io/crates/ring
#               (BoringSSL's code, built without assembly)
#   SHA-512     libavb (lib/libavb)
LOCAL_DIR := $(GET_LOCAL_DIR)

MODULE := $(LOCAL_DIR)

TRUSTY_SRC := $(abspath $(LOCAL_DIR)/../../../src/trusty)
DICE_SRC := $(TRUSTY_SRC)/external/open-dice
RING_SRC := $(TRUSTY_SRC)/external/rust/android-crates-io/crates/ring
AVB_SRC := $(abspath $(LOCAL_DIR)/../../../src/avb)

ifeq ($(wildcard $(DICE_SRC)/src/android.c),)
$(error open-dice not found in $(DICE_SRC): run scripts/trusty_fetch.sh)
endif
ifeq ($(wildcard $(RING_SRC)/crypto/curve25519/curve25519.c),)
$(error ring not found in $(RING_SRC): run scripts/trusty_fetch.sh)
endif

# users include "dice/android.h"; dice/config.h is the Ed25519 one
GLOBAL_INCLUDES += \
    $(LOCAL_DIR)/include \
    $(DICE_SRC)/include \
    $(DICE_SRC)/include/dice/config/boringssl_ed25519 \
    $(DICE_SRC)/include/dice/config/android

MODULE_INCLUDES += $(LOCAL_DIR) $(RING_SRC)/include $(RING_SRC) $(AVB_SRC)/libavb/crypto

MODULE_COMPILEFLAGS += -DAVB_COMPILATION -DOPENSSL_NO_ASM \
    -Wno-shadow -Wno-sign-compare -Wno-strict-prototypes -Wno-missing-prototypes \
    -Wno-missing-declarations -Wno-unused-parameter

MODULE_SRCS += \
    $(LOCAL_DIR)/dice_ops.c \
    $(LOCAL_DIR)/dice_sha512.c \
    $(LOCAL_DIR)/ed25519.c \
    $(DICE_SRC)/src/android.c \
    $(DICE_SRC)/src/cbor_cert_op.c \
    $(DICE_SRC)/src/cbor_reader.c \
    $(DICE_SRC)/src/cbor_writer.c \
    $(DICE_SRC)/src/clear_memory.c \
    $(DICE_SRC)/src/dice.c \
    $(DICE_SRC)/src/utils.c \
    $(RING_SRC)/crypto/curve25519/curve25519.c \
    $(RING_SRC)/crypto/mem.c

MODULE_DEPS += lib/libavb

include make/module.mk
