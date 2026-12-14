#!/bin/bash
# Build Trusty (secure-world kernel and its trusted apps) for TF-A's BL32 slot (S4).
#
# Usage: scripts/trusty_build.sh [project]        default project: generic-arm64
#   -> build/trusty/build-<project>/lk.bin
#
# Projects used here:
#   generic-arm64          Trusty at S-EL1 under TF-A's Trusty dispatcher (S4)
#   msoc-trusty-hafnium    Trusty as a secure partition plus Hafnium for msoc (S5); build it
#                          into its own directory: TRUSTY_OUT=$PWD/build/trusty-hafnium (absolute: the
#                          build runs from src/trusty)
#                          -> .../lk.bin and .../external/hafnium/hafnium.bin
#
# GIC_VERSION (default 3) must match the machine: Trusty drives the GIC itself for its
# secure interrupts. JOBS limits the parallel jobs; TRUSTY_OUT is another build directory.
#
# The source tree comes from scripts/trusty_fetch.sh (src/trusty). The build is Trusty's own:
# its envsetup.sh selects the prebuilt clang, Rust and make of the tree, and the project
# makefiles are in src/trusty/trusty/device/arm/generic-arm64/project. This is the command
# trusty/vendor/google/aosp/scripts/build.py runs, without the test and packaging steps.
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
TOP=$ROOT/src/trusty
PROJECT=${1:-generic-arm64}
[ -f $TOP/trusty/vendor/google/aosp/scripts/envsetup.sh ] || { echo "run scripts/trusty_fetch.sh first" >&2; exit 1; }

# Some rules of the tree put $(PATH) on a command line unquoted (external/hafnium/rules.mk).
# Under WSL the PATH has Windows directories with spaces and parentheses, which breaks those
# commands, so the build gets a PATH without them.
PATH=$(echo "$PATH" | tr ':' '\n' | grep -v '[ ()]' | grep -v '^/mnt/' | paste -sd:)
export PATH

cd $TOP
set +u
source trusty/vendor/google/aosp/scripts/envsetup.sh
set -u
export GIC_VERSION=${GIC_VERSION:-3}
# the aidl of the release built from source (scripts/aidl_build.sh): the prebuilt one of the
# tree is newer than the release's binder (trusty/user/base/make/aidl.mk takes AIDL_TOOL)
if [ -x $ROOT/build/aidl/aidl ]; then export AIDL_TOOL=$ROOT/build/aidl/aidl; fi
export BUILDROOT=${TRUSTY_OUT:-$ROOT/build/trusty}
export BUILDID=${BUILDID:-local}
mkdir -p $BUILDROOT
# Hafnium's rules.mk regenerates its offsets header (structure offsets for the assembly
# sources) only when offsets.c itself changes, not when a structure does. With a stale header
# the secondary CPUs hang in Hafnium's entry code and the kernel reports "CPU1: failed to come
# online" (seen in a build directory that was kept over the move from Hafnium v2.12 to v2.13).
# So the header is generated again on every build.
rm -f $BUILDROOT/build-$PROJECT/external/hafnium/gen/offsets.o
$BUILDTOOLS_BINDIR/make $PROJECT -f $LKROOT/makefile -j"${JOBS:-$(nproc)}"
ls -la $BUILDROOT/build-$PROJECT/lk.bin
# Host tools of the build that are used at run time (rpmb_dev, started by scripts/qemu-wrap)
# are linked against the libc++ of the tree's clang by its path in src/trusty. A copy next
# to them keeps a built tree working when src/trusty is not there any more.
HT=$BUILDROOT/build-$PROJECT/host_tools
if [ -x $HT/rpmb_dev ]; then
  lib=$(ldd $HT/rpmb_dev | awk '$1 == "libc++.so" && $3 ~ /^\// {print $3}')
  [ -n "$lib" ] || { echo "cannot find the libc++.so of $HT/rpmb_dev" >&2; exit 1; }
  mkdir -p $HT/lib
  cp -f "$lib" $HT/lib/libc++.so
  LD_LIBRARY_PATH=$HT/lib $HT/rpmb_dev --help > /dev/null 2>&1 || true
  ls -la $HT/rpmb_dev $HT/lib/libc++.so
fi
