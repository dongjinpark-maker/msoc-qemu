# FMP trusted app (main.c). trusty/project/msoc-trusty-hafnium.mk adds it to the build; the
# hardware key service lets it in with patches/trusty-trusty-user-app-sample.

LOCAL_DIR := $(GET_LOCAL_DIR)

MODULE := $(LOCAL_DIR)

MANIFEST := $(LOCAL_DIR)/manifest.json

MODULE_INCLUDES += \
	$(LOCAL_DIR)/include \

MODULE_SRCS := \
	$(LOCAL_DIR)/main.c \
	$(LOCAL_DIR)/fmp_kw.c \
	$(LOCAL_DIR)/fmp_crypto.c \

MODULE_LIBRARY_DEPS := \
	trusty/user/base/lib/libc-trusty \
	trusty/user/base/lib/hwkey \
	trusty/user/base/lib/rng \
	trusty/user/base/lib/tipc \
	external/boringssl \

include make/trusted_app.mk
