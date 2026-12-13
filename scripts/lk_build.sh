#!/bin/bash
# Build LK for QEMU arm64 with the Ubuntu cross toolchain.
#
# Usage: scripts/lk_build.sh [project]
#   qemu-virt-arm64-android   (default) upstream LK + bootloader/ overlay: the Android bootloader
#   msoc-arm64-android        the same bootloader for the msoc machine (S3e)
#   qemu-virt-arm64-test      upstream LK only (S3b)
#
# Sources:  src/lk (upstream, pinned commit in plan.md)  +  bootloader/ (this repository)
# Output:   build/lk/build-<project>/lk.elf, lk.bin
#
# Environment:
#   LK_BUILDROOT     output root (default build/lk)
#   LK_LOAD_OFFSET   where LK is linked, as an offset from the start of DRAM (0x40000000).
#                    Default is upstream's 0x100000. TF-A loads BL33 at 0x60000000, so the
#                    BL33 build uses LK_LOAD_OFFSET=0x20000000 (see scripts/tfa_build.sh).
#                    MEMSIZE (the size LK assumes before it reads the device tree) is
#                    raised to 1 GiB with it, because the image must fit below it.
#   LK_EXTRA_DEFINES more compile-time defines, e.g. "MSOC_TRUSTY_FFA=1" (scripts/tfa_build.sh
#                    sets it; see board_fixup_fdt in bootloader/target/qemu-virt-android)
#
# LK expects a bare-metal aarch64-elf toolchain. With aarch64-linux-gnu-gcc two things need
# to be switched off:
#   - dlmalloc takes the Linux path (mremap) because the compiler predefines `linux`
#   - libgcc's outline atomics pull in __getauxval, which does not exist without a libc
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
PROJECT=${1:-qemu-virt-arm64-android}
BUILDROOT=${LK_BUILDROOT:-$ROOT/build/lk}   # LK_BUILDROOT: build somewhere else, e.g. while a device is using build/lk
mkdir -p $BUILDROOT
cd $ROOT/src/lk
# LKINC and BUILDROOT go through the environment: LK's makefile adds its own root to LKINC,
# which a command line variable would prevent.
LKINC=$ROOT/bootloader BUILDROOT=$BUILDROOT \
make -j"$(nproc)" "$PROJECT" \
  ARCH_arm64_TOOLCHAIN_PREFIX=aarch64-linux-gnu- \
  ARCH_arm64_COMPILEFLAGS="-mno-outline-atomics" \
  EXTERNAL_DEFINES="HAVE_MREMAP=0 ${LK_EXTRA_DEFINES:-}" \
  ${LK_LOAD_OFFSET:+KERNEL_LOAD_OFFSET=$LK_LOAD_OFFSET MEMSIZE=0x40000000}
ls -la $BUILDROOT/build-$PROJECT/lk.elf $BUILDROOT/build-$PROJECT/lk.bin
