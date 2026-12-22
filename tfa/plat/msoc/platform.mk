#
# TF-A platform for the "msoc" QEMU machine (machine/hw/arm/msoc.c in the project).
#
# msoc is the QEMU virt machine with a mobile SoC's memory map and a few SoC blocks, so the
# platform is the QEMU one with its own platform_def.h and power management.
#
# SPDX-License-Identifier: BSD-3-Clause
#

# Interrupt controller the firmware is built for: 2 or 3. It must match the machine
# ("-machine msoc,gic-version=N"). The addresses differ: include/platform_def.h.
MSOC_GIC_VERSION	?=	3
# "override": the QEMU platform makefile assigns its default after this line
override QEMU_USE_GIC_DRIVER	:=	QEMU_GICV${MSOC_GIC_VERSION}

include plat/qemu/qemu/platform.mk

$(eval $(call add_define,MSOC_GIC_VERSION))

# our platform_def.h first; the rest still comes from the QEMU platform
PLAT_INCLUDES		:=	-Iplat/msoc/include ${PLAT_INCLUDES}

# Images come from fixed slots of the boot storage instead of a FIP, and each stage checks
# the signature of what it loads (include/msoc_boot0.h, include/msoc_secure_boot.h).
# MSOC_KEY_DIR: directory holding the generated msoc_root_pubkey.h. MSOC_SIGN_ALG: the one
# signature algorithm of the boot chain; the root key must be of that kind.
#   ecdsa-p384 (default)  ECDSA P-384 / SHA-384. MSOC_P384_IMPL picks the verification code:
#                           msoc (default)  msoc_p384.c, written for the boot stages
#                           mbedtls         Mbed TLS from MSOC_MBEDTLS_DIR (about ten times the
#                                           instructions per signature; kept as the reference)
#                         The hash is msoc_sha384.c with either.
#   rsa4096               RSA-4096 / SHA-512, libavb from MSOC_AVB_DIR
# scripts/tfa_build.sh passes all of them.
MSOC_SIGN_ALG		?=	ecdsa-p384
PLAT_INCLUDES		+=	-I${MSOC_KEY_DIR}
MSOC_BOOT_SOURCES	:=	plat/msoc/msoc_io_storage.c		\
				plat/msoc/msoc_ufs.c			\
				plat/msoc/msoc_image_verify.c		\
				plat/msoc/msoc_secure_boot.c		\
				plat/msoc/msoc_memcpy.c

ifeq (${MSOC_SIGN_ALG},ecdsa-p384)
MSOC_P384_IMPL		?=	msoc
MSOC_BOOT_SOURCES	+=	plat/msoc/msoc_sha384.c
ifeq (${MSOC_P384_IMPL},msoc)
MSOC_BOOT_SOURCES	+=	plat/msoc/msoc_p384.c
else ifeq (${MSOC_P384_IMPL},mbedtls)
ifeq ($(wildcard ${MSOC_MBEDTLS_DIR}/library/ecdsa.c),)
$(error MSOC_MBEDTLS_DIR does not point at the Mbed TLS source: build with scripts/tfa_build.sh msoc)
endif
MBEDTLS_CONFIG_FILE	:=	"<msoc_mbedtls_config.h>"
$(eval $(call add_define,MBEDTLS_CONFIG_FILE))
PLAT_INCLUDES		+=	-I${MSOC_MBEDTLS_DIR}/include
LIBMBEDTLS_SRCS		:=	$(addprefix ${MSOC_MBEDTLS_DIR}/library/,	\
				asn1parse.c asn1write.c bignum.c bignum_core.c	\
				constant_time.c ecdsa.c ecp.c ecp_curves.c	\
				memory_buffer_alloc.c platform.c platform_util.c)
LIBMBEDTLS_CFLAGS	+=	-Wno-error=redundant-decls
$(eval $(call MAKE_LIB,mbedtls))
MSOC_BOOT_SOURCES	+=	plat/msoc/msoc_mbedtls_crypto.c
else
$(error MSOC_P384_IMPL is msoc or mbedtls)
endif
else ifeq (${MSOC_SIGN_ALG},rsa4096)
ifeq ($(wildcard ${MSOC_AVB_DIR}/libavb/avb_rsa.c),)
$(error MSOC_AVB_DIR does not point at the libavb source: build with scripts/tfa_build.sh msoc)
endif
PLAT_INCLUDES		+=	-I${MSOC_AVB_DIR} -I${MSOC_AVB_DIR}/libavb/crypto
MSOC_BOOT_SOURCES	+=	plat/msoc/msoc_avb_crypto.c
else
$(error unknown MSOC_SIGN_ALG "${MSOC_SIGN_ALG}")
endif

BL1_SOURCES		:=	$(filter-out ${PLAT_QEMU_COMMON_PATH}/qemu_io_storage.c,${BL1_SOURCES})	\
				${MSOC_BOOT_SOURCES}					\
				plat/msoc/msoc_bl1_exit.S

# The boot ROM leaves at EL3 into BL1 (msoc_bl1_exit.S), not through el3_exit
BL1_LDFLAGS		+=	$(call ld_prefix,--wrap=el3_exit)
BL2_SOURCES		:=	$(filter-out ${PLAT_QEMU_COMMON_PATH}/qemu_io_storage.c,${BL2_SOURCES})	\
				${MSOC_BOOT_SOURCES}					\
				plat/msoc/msoc_epbl.c					\
				plat/msoc/msoc_epbl_bl2.S

# EPBL is TF-A's BL2 at EL3 (msoc_epbl.c). The option is one TF-A derives itself, from
# RESET_TO_BL2 or ENABLE_RME, so it has to come from the make command line
# (scripts/tfa_build.sh passes it).
ifneq (${BL2_RUNS_AT_EL3},1)
$(error the msoc platform needs BL2_RUNS_AT_EL3=1 on the make command line)
endif
# The QEMU platform's BL2 setup calls enable_mmu_el1(); at EL3 it has to be the EL3 one
BL2_LDFLAGS		+=	$(call ld_prefix,--wrap=enable_mmu_el1)

# Lowest rollback count the stages accept (stands in for an OTP/RPMB counter)
MSOC_SB_MIN_RP_COUNT	?=	0
$(eval $(call add_define,MSOC_SB_MIN_RP_COUNT))

# EPBL (TF-A's BL2): run the signature check in front of the QEMU platform's post-load handler
TF_LDFLAGS		+=	$(call ld_prefix,--wrap=bl2_plat_handle_post_image_load)

# Trusty dispatcher: it looks at the first instruction of the secure OS through a dynamic
# mapping, so BL31's translation table library needs that interface. (On this platform the
# secure RAM is mapped already; the extra mapping is refused and the read still works.)
ifeq (${SPD},trusty)
BL31_CFLAGS		+=	-DPLAT_XLAT_TABLES_DYNAMIC=1
endif

# PSCI system reset through the PMU instead of the virt machine's secure GPIO
BL31_SOURCES		:=	$(filter-out ${PLAT_QEMU_COMMON_PATH}/qemu_pm.c,${BL31_SOURCES})	\
				plat/msoc/msoc_pm.c

# CPU affinity values as on the Exynos 2600 (0x<n>00): eight single-core "clusters"
BL31_SOURCES		:=	$(filter-out ${PLAT_QEMU_COMMON_PATH}/topology.c,${BL31_SOURCES})	\
				plat/msoc/msoc_topology.c

# Calls of the normal world: key mode of the UFS block's inline encryption (FMP)
BL31_SOURCES		+=	plat/msoc/msoc_sip_svc.c

# SMCCC TRNG service for the secure OS (Trusty of Android 17 needs it), entropy from RNDR
TRNG_SUPPORT		:=	1
BL31_SOURCES		+=	plat/msoc/msoc_trng.c

# plat/qemu/common has a few sections that are only compiled for PLAT=qemu
PLAT_qemu		:=	1
$(eval $(call add_define,PLAT_qemu))
